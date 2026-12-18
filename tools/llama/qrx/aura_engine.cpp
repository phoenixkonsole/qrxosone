// Aura's inference engine, see aura_engine.h. Uses only libllama's C API (llama.h) and ggml's
// thread pool, so it builds wherever llama.cpp builds: on QRX OS One 64 and, for tests, on the host.
#include "aura_engine.h"
#include "llama.h"
#include "ggml-cpu.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <pthread.h>
#include <vector>

#if defined(__AROS__)
extern "C" int qrx_usable_cores(void);
extern "C" unsigned long qrx_mem_free(void);
extern "C" uint64_t qrx_now_us(void);
extern "C" int ggml_cpu_qrx_host_door(void);     // ggml-cpu.c (the port's patch)
#else
static int ggml_cpu_qrx_host_door(void) { return 0; }
#include <unistd.h>
static int qrx_usable_cores(void) { long n = sysconf(_SC_NPROCESSORS_ONLN); return n > 0 ? (int)n : 1; }
static unsigned long qrx_mem_free(void) { return (unsigned long)sysconf(_SC_AVPHYS_PAGES) * (unsigned long)sysconf(_SC_PAGESIZE); }
static uint64_t qrx_now_us(void) { return 0; }
#endif

static double now_ms() {
    uint64_t us = qrx_now_us();
    if (us) return us / 1000.0;
    using namespace std::chrono;
    return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

extern "C" void aura_params_default(aura_params * p) {
    memset(p, 0, sizeof *p);
    p->threads = 0;
    p->ctx = 2048;
    p->batch = 256;
    p->max_tokens = 384;
    p->temp = 0.4f;               // small models drift less (and keep their German) when cooler
    p->top_k = 40;
    p->top_p = 0.9f;
    p->min_p = 0.05f;
    p->repeat_penalty = 1.1f;
    p->repeat_last_n = 64;
    p->seed = 0;
    p->kv_f32 = 0;
    p->flash_attn = 0;
    p->poll = 50;
    p->use_knowledge = 1;
    p->lang = 1;
    snprintf(p->name, sizeof p->name, "Aura");
    snprintf(p->system, sizeof p->system, "%s",
        "You are %s, the AI assistant built into QRX OS One. QRX OS One is a desktop operating system "
        "based on AROS, the open source AmigaOS compatible system; QRX OS One 64 runs 64-bit AROS on "
        "several cores of the 68100EC64 processor. You run locally on this computer with llama.cpp, "
        "without internet. Answer in the language of the user (German or English), briefly and "
        "helpfully. If you are not sure, say so.");
}

// the default system prompt in German: small models write much better German when they are
// instructed in German (and copy its wording); "%s" is the assistant's name
extern "C" const char * aura_default_system(int german) {
    if (german)
        return "Du bist %s, die KI-Assistentin von QRX OS One. QRX OS One ist ein Desktop-Betriebssystem auf "
               "Basis von AROS, dem freien, zu AmigaOS kompatiblen System. QRX OS One 64 ist die 64-Bit-Ausgabe "
               "und nutzt mehrere Kerne des Prozessors 68100EC64. Du läufst lokal auf diesem Computer, mit "
               "llama.cpp und ohne Internet. Antworte immer auf Deutsch, in korrekten und natürlichen Sätzen, "
               "kurz und freundlich. Wenn du etwas nicht sicher weißt, sag das ehrlich.";
    aura_params p;
    static char en[2048];
    aura_params_default(&p);
    snprintf(en, sizeof en, "%s", p.system);
    return en;
}

namespace {

// ---------------------------------------------------------------- knowledge (knowledge.tsv)
// Lower case, German umlauts as ae/oe/ue/ss (UTF-8), so "Prozessor" and "Menü" match "menue".
std::string fold(const std::string & in) {
    std::string o;
    for (size_t i = 0; i < in.size(); i++) {
        unsigned char c = (unsigned char) in[i];
        if (c == 0xC3 && i + 1 < in.size()) {
            unsigned char d = (unsigned char) in[i + 1];
            const char * r = nullptr;
            switch (d) {
                case 0xA4: case 0x84: r = "ae"; break;
                case 0xB6: case 0x96: r = "oe"; break;
                case 0xBC: case 0x9C: r = "ue"; break;
                case 0x9F: r = "ss"; break;
            }
            if (r) { o += r; i++; continue; }
        }
        o += (char) (c >= 'A' && c <= 'Z' ? c + 32 : c);
    }
    return o;
}
static bool word_char(char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || (unsigned char) c >= 0x80; }

// general: keywords that start with "~" in the file; such an entry (QRX OS One, the Amiga, Aura) counts
// half, so a more specific one wins when both match
struct kb_entry { std::string id; std::vector<std::string> keys; std::string de, en; bool general = false; };

std::vector<kb_entry> kb_load(const char * path) {
    std::vector<kb_entry> kb;
    FILE * f = path && *path ? fopen(path, "r") : nullptr;
    if (!f) return kb;
    char line[4096];
    while (fgets(line, sizeof line, f)) {
        if (line[0] == '#' || line[0] == '\n') continue;
        std::string l(line);
        while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.pop_back();
        std::vector<std::string> fld;
        size_t a = 0, b;
        while ((b = l.find('\t', a)) != std::string::npos) { fld.push_back(l.substr(a, b - a)); a = b + 1; }
        fld.push_back(l.substr(a));
        if (fld.size() < 4) continue;
        kb_entry e;
        e.id = fld[0];
        std::string k = fold(fld[1]);
        if (!k.empty() && k[0] == '~') { e.general = true; k.erase(0, 1); }
        a = 0;
        while (true) {
            b = k.find(',', a);
            std::string w = k.substr(a, b == std::string::npos ? std::string::npos : b - a);
            while (!w.empty() && w[0] == ' ') w.erase(0, 1);
            while (!w.empty() && w.back() == ' ') w.pop_back();
            if (!w.empty()) e.keys.push_back(w);
            if (b == std::string::npos) break;
            a = b + 1;
        }
        e.de = fld[2];
        e.en = fld[3];
        kb.push_back(e);
    }
    fclose(f);
    return kb;
}

// the entries that fit a question best: at most two, the second only if it scores half the first
std::vector<const kb_entry *> kb_match(const std::vector<kb_entry> & kb, const std::string & question) {
    std::string q = fold(question);
    std::vector<std::pair<int, const kb_entry *>> scored;
    for (const auto & e : kb) {
        int score = 0, hits = 0;
        // the longest keywords first; a keyword inside a place already matched does not count again
        // ("qrx os one 64" is one match, not four)
        std::vector<std::string> keys = e.keys;
        std::sort(keys.begin(), keys.end(), [](const std::string & x, const std::string & y) { return x.size() > y.size(); });
        std::vector<std::pair<size_t, size_t>> spans;
        for (const auto & k : keys) {
            for (size_t p = q.find(k); p != std::string::npos; p = q.find(k, p + 1)) {
                bool inside = false;
                for (auto & sp : spans) if (p >= sp.first && p + k.size() <= sp.second) inside = true;
                if (inside) continue;
                // at the start of a word; at its end too, unless the keyword is 4 letters or more (German
                // forms: "programm" in "programme", "chip" in "chips")
                bool before = p == 0 || !word_char(q[p - 1]) || !word_char(k[0]);
                bool after = p + k.size() >= q.size() || !word_char(q[p + k.size()]) || !word_char(k.back()) || k.size() >= 4;
                if (before && after) { score += 10 + (int) k.size(); hits++; spans.emplace_back(p, p + k.size()); break; }
            }
        }
        if (score > 0) scored.emplace_back((score + (hits - 1) * 8) / (e.general ? 2 : 1), &e);
    }
    std::sort(scored.begin(), scored.end(), [](const auto & x, const auto & y) { return x.first > y.first; });
    std::vector<const kb_entry *> out;
    for (size_t i = 0; i < scored.size() && i < 2; i++)
        if (i == 0 || scored[i].first * 2 >= scored[0].first) out.push_back(scored[i].second);
    return out;
}

enum cmd_t { CMD_NONE, CMD_LOAD, CMD_ASK, CMD_NEWCHAT, CMD_QUIT };

struct engine {
    pthread_t worker;
    std::mutex mu;                      // guards everything below that the caller reads
    std::condition_variable cv;
    cmd_t cmd = CMD_NONE;
    aura_params params{}, pending{};
    std::string question;
    std::string text;                   // the answer being written (what the user sees)
    aura_snapshot_t snap{};
    std::atomic<bool> stop{false};
    aura_notify_fn notify = nullptr;
    void * notify_user = nullptr;

    // the worker's own (no lock needed)
    llama_model * model = nullptr;
    llama_context * ctx = nullptr;
    llama_sampler * smpl = nullptr;
    llama_batch_ext * batch = nullptr;
    ggml_threadpool * pool = nullptr;
    const llama_vocab * vocab = nullptr;
    std::vector<std::pair<std::string, std::string>> messages;   // role, content
    std::vector<kb_entry> kb;
    int prev_len = 0;                   // characters of the formatted chat already in the KV cache
    std::vector<char> formatted;

    void notify_caller() { if (notify) notify(notify_user); }
    void set_state(int st) {
        { std::lock_guard<std::mutex> l(mu); snap.state = st; }
        notify_caller();
    }
    void fail(const char * fmt, const char * arg = "") {
        { std::lock_guard<std::mutex> l(mu); snprintf(snap.error, sizeof snap.error, fmt, arg); snap.state = AURA_ERROR; }
        notify_caller();
    }

    void free_model() {
        if (batch) { llama_batch_ext_free(batch); batch = nullptr; }
        if (smpl) { llama_sampler_free(smpl); smpl = nullptr; }
        if (ctx) { llama_free(ctx); ctx = nullptr; }
        if (pool) { ggml_threadpool_free(pool); pool = nullptr; }
        if (model) { llama_model_free(model); model = nullptr; }
        vocab = nullptr;
        messages.clear();
        prev_len = 0;
    }

    void make_sampler() {
        if (smpl) llama_sampler_free(smpl);
        smpl = llama_sampler_chain_init(llama_sampler_chain_default_params());
        const aura_params & p = params;
        const bool penalize = p.repeat_penalty > 1.0f && p.repeat_last_n != 0;
        // The repeat penalty looks up every candidate in its table of recent tokens: with Gemma's 262144
        // tokens that was over half of the time per token on the 68100EC64. It only lowers the logits of
        // at most repeat_last_n distinct tokens, so the best K after it are always among the best
        // K + repeat_last_n before it: cut to those first, then penalize, then cut to K. Same result.
        const int keep = p.temp <= 0.0f ? 1 : p.top_k;
        if (penalize && keep > 0 && p.repeat_last_n > 0)
            llama_sampler_chain_add(smpl, llama_sampler_init_top_k(keep + p.repeat_last_n));
        if (penalize)
            llama_sampler_chain_add(smpl, llama_sampler_init_penalties(llama_vocab_n_tokens(vocab), p.repeat_last_n, p.repeat_penalty, 0.0f, 0.0f));
        if (p.temp <= 0.0f) {
            llama_sampler_chain_add(smpl, llama_sampler_init_greedy());
            return;
        }
        if (p.top_k > 0) llama_sampler_chain_add(smpl, llama_sampler_init_top_k(p.top_k));
        if (p.top_p > 0.0f && p.top_p < 1.0f) llama_sampler_chain_add(smpl, llama_sampler_init_top_p(p.top_p, 1));
        if (p.min_p > 0.0f) llama_sampler_chain_add(smpl, llama_sampler_init_min_p(p.min_p, 1));
        llama_sampler_chain_add(smpl, llama_sampler_init_temp(p.temp));
        llama_sampler_chain_add(smpl, llama_sampler_init_dist(p.seed ? p.seed : LLAMA_DEFAULT_SEED));
    }

    std::string system_prompt() const {
        // %s in the prompt is the assistant's name (any number of times)
        std::string out, s = params.system;
        for (size_t i = 0; i < s.size(); i++) {
            if (s[i] == '%' && i + 1 < s.size() && s[i + 1] == 's') { out += params.name; i++; }
            else out += s[i];
        }
        return out;
    }

    void reset_chat() {
        if (ctx) llama_memory_clear(llama_get_memory(ctx), true);
        messages.clear();
        std::string sys = system_prompt();
        if (!sys.empty()) messages.emplace_back("system", sys);
        prev_len = 0;
    }

    static bool progress_cb(float p, void * user) {
        engine * e = static_cast<engine *>(user);
        int v = (int)(p * 1000.0f);
        bool changed;
        { std::lock_guard<std::mutex> l(e->mu); changed = v / 10 != e->snap.progress / 10; e->snap.progress = v; }
        if (changed) e->notify_caller();
        return !e->stop.load();
    }

    void do_load() {
        free_model();
        { std::lock_guard<std::mutex> l(mu); snap.progress = 0; snap.error[0] = 0; snap.model_desc[0] = 0; }
        const aura_params & p = params;
        int n_threads = p.threads > 0 ? p.threads : qrx_usable_cores();

        // Does it fit? A model that does not fit cannot run, and on AROS 64 running out of memory used to
        // stop the whole machine. The estimate is aura_mem_needed(): file, KV cache, work buffers.
        {
            unsigned long fsz = 0;
            if (FILE * f = fopen(p.model, "rb")) {
                if (fseek(f, 0, SEEK_END) == 0) { long n = ftell(f); if (n > 0) fsz = (unsigned long) n; }
                fclose(f);
            }
            if (!fsz) { fail(p.lang == 2 ? "The model file is missing: %s" : "Die Modelldatei fehlt: %s", p.model); return; }
            unsigned long need = aura_mem_needed(fsz, p.ctx), have = qrx_mem_free();
            if (need > have) {
                char msg[160];
                snprintf(msg, sizeof msg, p.lang == 2 ? "Not enough memory for this model: it needs about %lu MB, %lu MB are free."
                                                      : "Zu wenig Arbeitsspeicher für dieses Modell: Es braucht etwa %lu MB, frei sind %lu MB.",
                         need >> 20, have >> 20);
                fail("%s", msg);
                return;
            }
        }
        set_state(AURA_LOADING);

        llama_model_params mp = llama_model_default_params();
        mp.n_gpu_layers = 0;
        mp.progress_callback = progress_cb;
        mp.progress_callback_user_data = this;
        model = llama_model_load_from_file(p.model, mp);
        if (!model) { fail("The model could not be loaded: %s", p.model); return; }
        vocab = llama_model_get_vocab(model);

        llama_context_params cp = llama_context_default_params();
        cp.n_ctx = p.ctx > 0 ? p.ctx : 2048;
        cp.n_batch = p.batch > 0 ? p.batch : 256;
        cp.n_ubatch = cp.n_batch;
        cp.n_seq_max = 1;
        cp.n_threads = n_threads;
        cp.n_threads_batch = n_threads;
        cp.no_perf = false;
        cp.flash_attn_type = p.flash_attn > 0 ? LLAMA_FLASH_ATTN_TYPE_ENABLED : p.flash_attn < 0 ? LLAMA_FLASH_ATTN_TYPE_AUTO : LLAMA_FLASH_ATTN_TYPE_DISABLED;
        if (p.kv_f32) { cp.type_k = GGML_TYPE_F32; cp.type_v = GGML_TYPE_F32; }
        ctx = llama_init_from_model(model, cp);
        if (!ctx) { free_model(); fail("Not enough memory for a context of this size%s", ""); return; }

        // one thread pool for the whole session: AROS makes a task per thread, too slow per token
        ggml_threadpool_params tpp = ggml_threadpool_params_default(n_threads);
        tpp.poll = (uint32_t)(p.poll < 0 ? 0 : p.poll > 100 ? 100 : p.poll);
        pool = ggml_threadpool_new(&tpp);
        if (pool) llama_attach_threadpool(ctx, pool, pool);

        batch = llama_batch_ext_init(ctx);
        kb = kb_load(p.knowledge);
        make_sampler();
        reset_chat();

        char desc[128];
        llama_model_desc(model, desc, sizeof desc);
        {
            std::lock_guard<std::mutex> l(mu);
            snprintf(snap.model_desc, sizeof snap.model_desc, "%s, %llu MB", desc,
                     (unsigned long long)(llama_model_size(model) / (1024 * 1024)));
            snap.ctx_size = (int)llama_n_ctx(ctx);
            snap.threads = n_threads;
            snap.host_door = ggml_cpu_qrx_host_door();
            snap.knowledge_entries = (int) kb.size();
            snap.ctx_used = 0;
            snap.progress = 1000;
        }
        set_state(AURA_READY);
    }

    // feed tokens at the end of the KV cache, logits for the last; false on failure
    bool feed(const llama_token * toks, int n) {
        int n_batch = (int)llama_n_batch(ctx);
        for (int i = 0; i < n; i += n_batch) {
            int m = n - i < n_batch ? n - i : n_batch;
            llama_pos pos0 = llama_memory_seq_pos_max(llama_get_memory(ctx), 0) + 1;
            llama_batch_ext_clear(batch);
            for (int j = 0; j < m; j++) {
                int32_t idx = llama_batch_ext_add_token(batch, 0, toks[i + j]);
                llama_pos pos = pos0 + j;
                llama_batch_ext_set_pos(batch, idx, &pos);
            }
            llama_batch_ext_set_output_logits(batch, m - 1, i + m == n);
            if (llama_process(ctx, LLAMA_PROCESS_TYPE_DECODE, batch) != 0) return false;
            if (stop.load()) return false;
        }
        return true;
    }

    int format(bool add_ass) {
        const char * tmpl = llama_model_chat_template(model, nullptr);
        std::vector<llama_chat_message> msgs;
        for (auto & m : messages) msgs.push_back({m.first.c_str(), m.second.c_str()});
        if (formatted.size() < 4096) formatted.resize(4096);
        int n = llama_chat_apply_template(tmpl, msgs.data(), msgs.size(), add_ass, formatted.data(), formatted.size());
        if (n > (int)formatted.size()) {
            formatted.resize(n + 1);
            n = llama_chat_apply_template(tmpl, msgs.data(), msgs.size(), add_ass, formatted.data(), formatted.size());
        }
        return n;
    }

    void do_ask() {
        if (!model) { fail("No model is loaded.%s"); return; }
        {
            std::lock_guard<std::mutex> l(mu);
            text.clear();
            snap.text_len = 0; snap.prompt_tokens = 0; snap.gen_tokens = 0; snap.prompt_ms = 0; snap.gen_ms = 0;
            snap.context_reset = 0; snap.error[0] = 0;
        }
        set_state(AURA_THINKING);
        // matching knowledge goes to the model with the question (the window shows the question only)
        std::string content = question;
        {
            std::string used;
            if (params.use_knowledge && !kb.empty()) {
                auto hits = kb_match(kb, question);
                if (!hits.empty()) {
                    bool en = params.lang == 2;
                    std::string bg = en ? "Use these facts for your answer:\n"
                                        : "Nutze diese Fakten für deine Antwort:\n";
                    for (auto * e : hits) {
                        bg += "- " + (en ? e->en : e->de) + "\n";
                        used += (used.empty() ? "" : ",") + e->id;
                    }
                    content = bg + (en ? "\nQuestion: " : "\nFrage: ") + question;
                }
            }
            std::lock_guard<std::mutex> l(mu);
            snprintf(snap.knowledge_used, sizeof snap.knowledge_used, "%s", used.c_str());
        }
        messages.emplace_back("user", content);
        int n = format(true);
        if (n < 0) { messages.pop_back(); fail("This model has no chat template llama.cpp knows.%s"); return; }

        std::string part(formatted.data() + prev_len, n - prev_len);
        bool first = prev_len == 0;
        int nt = -llama_tokenize(vocab, part.c_str(), (int32_t)part.size(), nullptr, 0, first, true);
        std::vector<llama_token> toks(nt > 0 ? nt : 1);
        nt = llama_tokenize(vocab, part.c_str(), (int32_t)part.size(), toks.data(), (int32_t)toks.size(), first, true);
        if (nt < 0) { messages.pop_back(); fail("The question could not be tokenized.%s"); return; }
        toks.resize(nt);

        int n_ctx = (int)llama_n_ctx(ctx);
        int used = llama_memory_seq_pos_max(llama_get_memory(ctx), 0) + 1;
        int reserve = params.max_tokens > 0 ? params.max_tokens : 256;
        if (used + nt + reserve > n_ctx && used > 0) {
            // too long: start again with the system prompt and only this question
            std::string q = content;
            reset_chat();
            messages.emplace_back("user", q);
            n = format(true);
            part.assign(formatted.data(), n);
            nt = -llama_tokenize(vocab, part.c_str(), (int32_t)part.size(), nullptr, 0, true, true);
            toks.assign(nt > 0 ? nt : 1, 0);
            nt = llama_tokenize(vocab, part.c_str(), (int32_t)part.size(), toks.data(), (int32_t)toks.size(), true, true);
            toks.resize(nt > 0 ? nt : 0);
            std::lock_guard<std::mutex> l(mu);
            snap.context_reset = 1;
        }
        if (nt + 8 >= n_ctx) { messages.pop_back(); fail("The question is longer than the context.%s"); return; }

        llama_sampler_reset(smpl);
        double t0 = now_ms();
        bool ok = feed(toks.data(), nt);
        double t1 = now_ms();
        {
            std::lock_guard<std::mutex> l(mu);
            snap.prompt_tokens = nt; snap.prompt_ms = t1 - t0;
        }
        if (!ok) {
            messages.pop_back();
            // the cache may hold part of the prompt: drop the whole conversation from it
            reset_chat();
            if (stop.load()) { set_state(AURA_READY); return; }
            fail("Evaluating the question failed.%s");
            return;
        }
        set_state(AURA_ANSWERING);

        std::string response;
        bool in_think = false;          // Qwen3 and others write <think>...</think> first: not shown
        int max_tokens = params.max_tokens > 0 ? params.max_tokens : 256;
        int gen = 0;
        double t2 = now_ms();
        while (gen < max_tokens && !stop.load()) {
            llama_token id = llama_sampler_sample(smpl, ctx, -1);
            if (llama_vocab_is_eog(vocab, id)) break;
            char buf[256];
            int k = llama_token_to_piece(vocab, id, buf, sizeof buf, 0, false);
            if (k < 0) break;
            std::string piece(buf, k);
            response += piece;
            gen++;
            // the visible text: without a think section
            std::string vis;
            {
                size_t a = response.find("<think>");
                if (a == std::string::npos) vis = response;
                else {
                    size_t b = response.find("</think>", a);
                    in_think = b == std::string::npos;
                    vis = response.substr(0, a) + (in_think ? std::string() : response.substr(b + 8));
                    size_t s = 0;
                    while (s < vis.size() && (vis[s] == '\n' || vis[s] == ' ')) s++;
                    vis.erase(0, s);
                }
            }
            {
                std::lock_guard<std::mutex> l(mu);
                text = vis;
                snap.text_len = text.size();
                snap.gen_tokens = gen;
                snap.gen_ms = now_ms() - t2;
                snap.ctx_used = llama_memory_seq_pos_max(llama_get_memory(ctx), 0) + 1;
            }
            notify_caller();
            if (!feed(&id, 1)) break;
        }
        {
            std::lock_guard<std::mutex> l(mu);
            snap.gen_ms = now_ms() - t2;
            snap.ctx_used = llama_memory_seq_pos_max(llama_get_memory(ctx), 0) + 1;
        }
        messages.emplace_back("assistant", response);
        int m = format(false);
        prev_len = m > 0 ? m : 0;
        // an answer that was stopped half way leaves the KV cache behind the template: start over
        // with the next question from what is in the cache (the template may add an end marker)
        if (stop.load()) {
            reset_chat();
        }
        set_state(AURA_READY);
    }

    void run() {
        llama_backend_init();
        for (;;) {
            cmd_t c;
            {
                std::unique_lock<std::mutex> l(mu);
                cv.wait(l, [this] { return cmd != CMD_NONE; });
                c = cmd;
                cmd = CMD_NONE;
                if (c == CMD_LOAD) params = pending;
            }
            stop = false;
            if (c == CMD_QUIT) break;
            if (c == CMD_LOAD) do_load();
            else if (c == CMD_ASK) do_ask();
            else if (c == CMD_NEWCHAT) { reset_chat(); std::lock_guard<std::mutex> l(mu); text.clear(); snap.text_len = 0; snap.ctx_used = 0; }
            notify_caller();
        }
        free_model();
        llama_backend_free();
    }
};

engine * E = nullptr;

bool post(cmd_t c) {
    std::lock_guard<std::mutex> l(E->mu);
    if (E->cmd != CMD_NONE) return false;
    int st = E->snap.state;
    if (c == CMD_ASK && st != AURA_READY && !(st == AURA_ERROR && E->model)) return false;
    if (c != CMD_QUIT && c != CMD_LOAD && (st == AURA_LOADING || st == AURA_THINKING || st == AURA_ANSWERING)) return false;
    E->cmd = c;
    E->cv.notify_one();
    return true;
}

} // namespace

extern "C" {

void aura_init(aura_notify_fn notify, void * user) {
    if (E) return;
    llama_log_set([](enum ggml_log_level level, const char * text, void *) {
        if (level >= GGML_LOG_LEVEL_ERROR || getenv("AURA_DEBUG")) fputs(text, stderr);
    }, nullptr);
    E = new engine;
    E->notify = notify;
    E->notify_user = user;
    // the engine's thread: loading, the tokenizer's regular expressions and llama.cpp's graph code
    // want a deep stack, and AROS allocates a thread's stack in full: 4 MB
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 4u * 1024 * 1024);
    pthread_create(&E->worker, &attr, [](void *) -> void * { E->run(); return nullptr; }, nullptr);
    pthread_attr_destroy(&attr);
}

void aura_shutdown(void) {
    if (!E) return;
    E->stop = true;
    { std::lock_guard<std::mutex> l(E->mu); E->cmd = CMD_QUIT; E->cv.notify_one(); }
    pthread_join(E->worker, nullptr);
    delete E;
    E = nullptr;
}

int aura_load(const aura_params * p) {
    if (!E) return -1;
    {
        std::lock_guard<std::mutex> l(E->mu);
        int st = E->snap.state;
        if (st == AURA_THINKING || st == AURA_ANSWERING) E->stop = true;
        E->pending = *p;
        E->cmd = CMD_LOAD;
        E->cv.notify_one();
    }
    return 0;
}

void aura_update_sampling(const aura_params * p) {
    if (!E) return;
    std::lock_guard<std::mutex> l(E->mu);
    // only between answers: the worker reads params while it answers
    if (E->cmd != CMD_NONE || E->snap.state == AURA_THINKING || E->snap.state == AURA_ANSWERING || E->snap.state == AURA_LOADING) return;
    std::string old_sys = E->params.system, old_name = E->params.name;
    char model[512];
    memcpy(model, E->params.model, sizeof model);
    int threads = E->params.threads, ctxn = E->params.ctx, batch = E->params.batch, kv = E->params.kv_f32, fa = E->params.flash_attn, poll = E->params.poll;
    E->params = *p;
    // the rest needs a reload: keep what is loaded
    memcpy(E->params.model, model, sizeof model);
    E->params.threads = threads; E->params.ctx = ctxn; E->params.batch = batch; E->params.kv_f32 = kv; E->params.flash_attn = fa; E->params.poll = poll;
    if (E->model && E->vocab) E->make_sampler();
    if (E->model && (old_sys != p->system || old_name != p->name)) E->reset_chat();
}

void aura_new_chat(void) { if (E) post(CMD_NEWCHAT); }

int aura_ask(const char * q) {
    if (!E || !q || !*q) return -1;
    {
        std::lock_guard<std::mutex> l(E->mu);
        if (E->cmd != CMD_NONE || !E->model) return -1;
        int st = E->snap.state;
        if (st != AURA_READY && st != AURA_ERROR) return -1;
        E->question = q;
        E->cmd = CMD_ASK;
        E->cv.notify_one();
    }
    return 0;
}

void aura_stop(void) { if (E) E->stop = true; }

void aura_snapshot(aura_snapshot_t * s) {
    if (!E) { memset(s, 0, sizeof *s); return; }
    std::lock_guard<std::mutex> l(E->mu);
    *s = E->snap;
}

size_t aura_text(char * buf, size_t cap, size_t off) {
    if (!cap) return 0;
    buf[0] = 0;
    if (!E) return 0;
    std::lock_guard<std::mutex> l(E->mu);
    if (off >= E->text.size()) return 0;
    size_t n = E->text.size() - off;
    if (n > cap - 1) n = cap - 1;
    memcpy(buf, E->text.data() + off, n);
    buf[n] = 0;
    return n;
}

unsigned long aura_mem_free(void) { return qrx_mem_free(); }

unsigned long aura_mem_needed(unsigned long file_bytes, int ctx) {
    // the weights (read, not mapped), the KV cache (generous for models up to about 1.5B: 48 KB per
    // token in f16) and ggml's work buffers
    unsigned long kv = (unsigned long)(ctx > 0 ? ctx : 2048) * 48UL * 1024UL;
    return file_bytes + file_bytes / 20 + kv + 96UL * 1024UL * 1024UL;
}

int aura_auto_threads(void) { return qrx_usable_cores(); }

} // extern "C"
