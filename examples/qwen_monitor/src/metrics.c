#include "metrics.h"

#include <math.h>
#include <string.h>
#include "cJSON.h"

#define field cJSON_GetObjectItemCaseSensitive

static const cJSON *array(const cJSON *obj, const char *key) {
    const cJSON *item = field(obj, key);
    return cJSON_IsArray(item) ? item : NULL;
}

static double number(const cJSON *item, double max) {
    double v = cJSON_GetNumberValue(item);
    return v >= 0 && v <= max ? v : -1;
}

static int count(const cJSON *obj, const char *key) {
    double v = number(field(obj, key), 999999999);
    return v == (int)v ? (int)v : -1;
}

static double best_prefill(const cJSON *root) {
    double best = number(field(field(field(root, "best"), "prefill"), "tok_s"), 999999);
    if (best >= 0) return best;
    // Basalt falls back to recent reads of at least 512 uncached tokens.
    const cJSON *request;
    cJSON_ArrayForEach(request, array(root, "requests")) {
        int reused = count(request, "reused");
        int tokens = count(request, "prompt_tokens") - (reused > 0 ? reused : 0);
        double ms = number(field(request, "prompt_ms"), 1e9);
        if (tokens >= 512 && ms > 0) {
            double rate = tokens * 1000.0 / ms;
            if (rate > best && rate <= 999999) best = rate;
        }
    }
    return best;
}

static bool decode(const cJSON *root, metrics_t *m) {
    const cJSON *live = field(root, "live");
    const char *state = cJSON_GetStringValue(field(live, "state"));
    if (!state) return false;
    if (!strcmp(state, "idle")) m->state = IDLE;
    else if (!strcmp(state, "reading")) m->state = READING;
    else if (!strcmp(state, "generating")) m->state = GENERATING;
    else if (!strcmp(state, "loading")) m->state = LOADING;
    else if (!strcmp(state, "asleep")) m->state = ASLEEP;
    else if (!strcmp(state, "unloaded")) m->state = UNLOADED;
    else return false;

    const char *name = cJSON_GetStringValue(field(field(root, "engine"), "model"));
    if (name) {
        for (size_t i = 0; i < sizeof(m->model) - 1 && name[i]; ++i)
            m->model[i] = name[i] >= ' ' && name[i] <= '~' ? name[i] : '?';
    }
    m->requests = count(field(root, "totals"), "requests");
    m->seconds = m->state == GENERATING || m->state == READING
               ? number(field(live, "elapsed_s"), 999999) : -1;
    m->rate = -1;
    m->best_rate = -1;
    m->tokens = -1;
    if (m->state == GENERATING) {
        m->rate = number(field(live, "tok_s"), 999999);
        m->best_rate = number(field(field(field(root, "best"), "decode"), "tok_s"), 999999);
        m->tokens = count(live, "generated");
    } else if (m->state == READING) {
        m->rate = number(field(live, "prefill_tok_s_mean"), 999999);
        m->best_rate = best_prefill(root);
        m->tokens = count(live, "prompt_tokens");
    } else if (m->state == IDLE) {
        const cJSON *request;
        cJSON_ArrayForEach(request, array(root, "requests")) {
            m->rate = number(field(request, "decode_tok_s"), 999999);
            if (m->rate >= 0) {
                m->tokens = count(request, "output_tokens");
                m->seconds = number(field(request, "duration_s"), 999999);
                break;
            }
        }
    } else if (m->state == LOADING) {
        m->rate = number(field(field(live, "load"), "percent"), 100);
    }

    const cJSON *slots = field(live, "slots");
    m->active = count(slots, "active");
    m->slots = count(slots, "total");
    m->queued = count(live, "queued");
    const cJSON *gpu = cJSON_GetArrayItem(array(field(root, "hardware"), "gpus"), 0);
    m->gpu = number(field(gpu, "util"), 100);
    m->temp = number(field(gpu, "temp"), 150);
    double used = number(field(gpu, "mem_used"), 1e15);
    double total = number(field(gpu, "mem_total"), 1e15);
    m->vram = total > 0 && used >= 0 && used <= total ? lround(100 * used / total) : -1;

    const char *key = m->state == READING ? "prefill_tok_s_mean" : "tok_s";
    const cJSON *series = array(field(root, "history"), key);
    int i = HISTORY - cJSON_GetArraySize(series);
    for (int j = 0; j < HISTORY; ++j) m->history[j] = -1;
    const cJSON *point;
    cJSON_ArrayForEach(point, series) {
        double value = number(point, 999999);
        if (i >= 0 && value >= 0) m->history[i] = lround(value * 10);
        ++i;
    }
    return true;
}

bool metrics_parse(const char *body, size_t len, metrics_t *out) {
    *out = (metrics_t){ .state = BAD_DATA };
    if (!body || !len || len > BODY_LIMIT) return false;
    const char *end;
    cJSON *root = cJSON_ParseWithLengthOpts(body, len + 1, &end, true);
    bool ok = root && end == body + len && decode(root, out);
    cJSON_Delete(root);
    return ok;
}
