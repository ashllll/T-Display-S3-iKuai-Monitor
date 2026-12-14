#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "metrics.h"

static metrics_t parse(const char *json) {
    metrics_t m;
    assert(metrics_parse(json, strlen(json), &m));
    return m;
}

int main(void) {
    metrics_t m = parse(
        "{\"engine\":{\"model\":\"Demo\"},\"live\":{\"state\":\"generating\","
        "\"generated\":100,\"elapsed_s\":1.75,\"tok_s\":72.5,\"queued\":0,\"slots\":{\"total\":4,\"active\":2}},"
        "\"hardware\":{\"gpus\":[{\"util\":98,\"temp\":61,\"mem_used\":9000000000,\"mem_total\":12000000000}]},"
        "\"history\":{\"tok_s\":[1,null,72.5]}}");
    assert(m.state == GENERATING && !strcmp(m.model, "Demo"));
    assert(m.rate == 72.5f && m.tokens == 100 && m.active == 2 && m.slots == 4 && m.queued == 0);
    assert(m.seconds == 1.75f && m.requests == -1);
    assert(m.vram == 75 && m.gpu == 98 && m.temp == 61);
    assert(m.history[56] == -1 && m.history[57] == 10 && m.history[58] == -1 && m.history[59] == 725);
    m = parse("{\"live\":{\"state\":\"idle\",\"tok_s\":99},\"totals\":{\"requests\":42},\"requests\":["
              "{\"decode_tok_s\":null,\"duration_s\":10},{\"decode_tok_s\":45,\"output_tokens\":324,\"duration_s\":7.5}]}");
    assert(m.state == IDLE && m.rate == 45 && m.tokens == 324 && m.gpu == -1);
    assert(m.seconds == 7.5f && m.requests == 42);
    m = parse("{\"live\":{\"state\":\"reading\",\"elapsed_s\":0.25,\"prompt_tokens\":1200,\"prefill_tok_s_mean\":720},"
              "\"history\":{\"tok_s\":[1],\"prefill_tok_s_mean\":[720]}}");
    assert(m.state == READING && m.tokens == 1200 && m.rate == 720 && m.history[59] == 7200);
    assert(m.seconds == .25f);
    m = parse("{\"live\":{\"state\":\"loading\",\"load\":{\"percent\":57}}}");
    assert(m.state == LOADING && m.rate == 57);
    assert(parse("{\"live\":{\"state\":\"asleep\"}}").state == ASLEEP);
    assert(parse("{\"live\":{\"state\":\"unloaded\"}}").state == UNLOADED);
    m = parse("{\"live\":{\"state\":\"generating\",\"tok_s\":null,\"elapsed_s\":-2,\"queued\":-1},"
              "\"totals\":{\"requests\":1.5},"
              "\"hardware\":{\"gpus\":[{\"util\":180,\"mem_total\":0}]},\"requests\":[{\"decode_tok_s\":80}]}");
    assert(m.rate == -1 && m.gpu == -1 && m.queued == -1 && m.vram == -1);
    assert(m.seconds == -1 && m.requests == -1);
    m = parse("{\"live\":{\"state\":\"idle\"},\"requests\":{\"a\":{\"decode_tok_s\":45}},"
              "\"hardware\":{\"gpus\":{\"0\":{\"util\":92}}},\"history\":{\"tok_s\":{\"bad\":12}}}");
    assert(m.rate == -1 && m.gpu == -1 && m.history[59] == -1);
    const char *invalid[] = {"", "[]", "{", "{\"live\":{\"state\":\"other\"}}",
                             "{\"live\":{\"state\":\"idle\"}}x", "{\"error\":{}}"};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); ++i) {
        assert(!metrics_parse(invalid[i], strlen(invalid[i]), &m));
        assert(m.state == BAD_DATA);
    }
    assert(!metrics_parse("{}", BODY_LIMIT + 1, &m));
    puts("metrics OK");
}
