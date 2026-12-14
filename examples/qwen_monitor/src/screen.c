#include "screen.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include "lvgl.h"
#include "lcd_driver.h"

// Basalt console palette (web/app.css).
#define BG       0x090B0D
#define PANEL    0x0C0F12
#define RULE     0x1A2026
#define FG       0xE9ECEE
#define FG_2     0xA7B0B8
#define FG_3     0x7E8993
#define ACCENT   0xFF7A3D
#define OLIVINE  0xA3B84B
#define SULFUR   0xE9C341
#define GARNET   0xD93A5B
#define EMBER    0xF2662B
#define HOT      0xFFB547
#define PEAK     0xFFF1D6

enum { RATE, TOKENS, SLOTS, QUEUE, GPU, VRAM, TEMP, FIELDS };
enum { ROLL_MS = 320, STAGGER_MS = 30, BOOT_MS = 600, MAX_DT_MS = 50 };

typedef struct {
    lv_obj_t *clip, *cell[8];
    const lv_font_t *font;
    lv_text_align_t align;
    int width, digit_width, age[8];
    char text[9];
} roll_t;

static roll_t rolls[FIELDS];
static lv_obj_t *root, *model, *badge, *dot, *status, *caption, *duration, *unit, *counter;
static lv_obj_t *chart, *mask_top, *mask_bottom, *beam;
static int32_t history[HISTORY];
static int boot_ms, badge_x;
static float offset, velocity;
static int previous = -1;

static lv_obj_t *box(lv_obj_t *parent, int x, int y, int w, int h, unsigned color) {
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, w, h);
    lv_obj_set_style_bg_color(obj, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    return obj;
}

static lv_obj_t *label(lv_obj_t *parent, int x, int y, const lv_font_t *font,
                       unsigned color, const char *text) {
    lv_obj_t *obj = lv_label_create(parent);
    lv_obj_set_style_text_font(obj, font, 0);
    lv_obj_set_style_text_color(obj, lv_color_hex(color), 0);
    lv_label_set_text(obj, text);
    lv_obj_set_pos(obj, x, y);
    return obj;
}

static void init_roll(int id, int x, int y, int width, const lv_font_t *font,
                      lv_text_align_t align) {
    roll_t *r = &rolls[id];
    r->clip = box(root, x, y, width, font->line_height, id >= SLOTS ? PANEL : BG);
    lv_obj_set_style_text_color(r->clip, lv_color_hex(FG), 0);
    r->width = width;
    r->align = align;
    r->font = font;
    for (int c = '0'; c <= '9'; ++c) {
        int w = lv_font_get_glyph_width(font, c, 0);
        if (w > r->digit_width) r->digit_width = w;
    }
}

static int glyph_width(const roll_t *r, char c) {
    return c >= '0' && c <= '9' ? r->digit_width : lv_font_get_glyph_width(r->font, c, 0);
}

static int set_roll(int id, const char *text) {
    roll_t *r = &rolls[id];
    int len = strlen(text), width = 0;
    for (int i = 0; i < len; ++i) width += glyph_width(r, text[i]);
    if (len > 8 || width > r->width) return set_roll(id, "--");
    if (!strcmp(text, r->text)) return width;
    bool animate = len == (int)strlen(r->text) && text[0] != '-' && r->text[0] != '-';
    int x = r->align == LV_TEXT_ALIGN_RIGHT ? r->width - width :
            r->align == LV_TEXT_ALIGN_CENTER ? (r->width - width) / 2 : 0;
    int rank = 0;
    for (int i = len - 1; i >= 0; --i) {
        bool changed = animate && text[i] != r->text[i] &&
                       glyph_width(r, text[i]) == glyph_width(r, r->text[i]);
        r->age[i] = changed ? -rank++ * STAGGER_MS : ROLL_MS;
    }
    for (int i = 0; i < len; ++i) {
        if (!r->cell[i]) {
            r->cell[i] = lv_label_create(r->clip);
            lv_obj_set_style_text_font(r->cell[i], r->font, 0);
            lv_obj_set_style_text_line_space(r->cell[i], 2, 0);
            lv_obj_set_style_text_align(r->cell[i], LV_TEXT_ALIGN_CENTER, 0);
        }
        lv_obj_t *cell = r->cell[i];
        int w = glyph_width(r, text[i]);
        lv_obj_set_pos(cell, x, 0);
        lv_obj_set_width(cell, w);
        if (r->age[i] < ROLL_MS) lv_label_set_text_fmt(cell, "%c\n%c", r->text[i], text[i]);
        else lv_label_set_text_fmt(cell, "%c", text[i]);
        x += w;
    }
    for (int i = len; r->text[i]; ++i) lv_label_set_text(r->cell[i], "");
    strcpy(r->text, text);
    return width;
}

static bool roll_step(roll_t *r, int dt) {
    bool moving = false;
    for (int i = 0; r->text[i]; ++i) {
        if (r->age[i] >= ROLL_MS) continue;
        r->age[i] += dt;
        if (r->age[i] < ROLL_MS) moving = true;
        if (r->age[i] < 0) continue;
        int p = LV_MIN(r->age[i], ROLL_MS) * LV_BEZIER_VAL_MAX / ROLL_MS;
        int eased = lv_cubic_bezier(p, LV_BEZIER_VAL_FLOAT(.34f), LV_BEZIER_VAL_FLOAT(1.45f),
                                   LV_BEZIER_VAL_FLOAT(.64f), LV_BEZIER_VAL_MAX);
        lv_obj_set_y(r->cell[i], -((r->font->line_height + 2) * eased + LV_BEZIER_VAL_MAX / 2) / LV_BEZIER_VAL_MAX);
    }
    return moving;
}

static void show_status(state_t state, int completed) {
    static const struct { const char *text; unsigned color; } states[] = {
        [WIFI] = {"NO WI-FI", SULFUR}, [SYNCING] = {"SYNCING", FG_2}, [IDLE] = {"IDLE", FG_2},
        [READING] = {"PREFILL", ACCENT}, [GENERATING] = {"GENERATING", ACCENT},
        [LOADING] = {"LOADING", SULFUR}, [ASLEEP] = {"ASLEEP", FG_2},
        [UNLOADED] = {"UNLOADED", FG_2}, [OFFLINE] = {"OFFLINE", GARNET},
        [AUTH_ERROR] = {"AUTH ERROR", GARNET}, [BAD_DATA] = {"DATA ERROR", GARNET},
        [CONFIGURE] = {"SETUP", SULFUR}
    };
    const char *text = states[state].text;
    char notice[20];
    if (completed) {
        snprintf(notice, sizeof(notice), "IDLE +%d", completed);
        text = completed > 99 ? "IDLE 99+" : notice;
    }
    lv_color_t accent = lv_color_hex(completed ? OLIVINE : states[state].color);
    lv_label_set_text(status, text);
    lv_obj_set_style_text_color(status, accent, 0);
    lv_obj_set_style_bg_color(dot, accent, 0);
    lv_obj_set_style_bg_color(badge, lv_color_mix(accent, lv_color_hex(BG), 36), 0);
    int w = lv_text_get_width(text, strlen(text), &lv_font_montserrat_12, 0) + 30;
    lv_obj_set_width(badge, w);
    badge_x = LCD_W - 12 - w;
    offset = LCD_W + 6 - badge_x;
    velocity = 0;
    lv_obj_set_x(badge, LCD_W + 6);
}

// SNAPPY spring after a position displacement. The target stays fixed.
static bool status_step(int dt) {
    if (!offset && !velocity) return false;
    const float omega = 2 * 3.14159265f * 3.6f;
    int steps = (dt * 240) / 1000 + 1;
    float h = dt * .001f / steps;
    for (int i = 0; i < steps; ++i) {
        offset += velocity * h;
        velocity -= h * (omega * omega * offset + 2 * .82f * omega * velocity);
    }
    if (fabsf(offset) < .35f && fabsf(velocity) < 2.8f) offset = velocity = 0;
    lv_obj_set_x(badge, badge_x + lroundf(offset));
    return offset || velocity;
}

static bool boot_step(int dt) {
    if (boot_ms >= BOOT_MS) return false;
    boot_ms = LV_MIN(boot_ms + dt, BOOT_MS);
    float c = 1 - (float)boot_ms / BOOT_MS;
    int w = LCD_W, h = 2, opacity = 255;
    if (c >= .82f) {
        float t = (1 - c) / .18f;
        w = h = 2 + 6 * t;
        opacity = 100 + 155 * t;
    } else if (c >= .5f) {
        float t = (.82f - c) / .32f;
        float u = 1 - t;
        w = 8 + (LCD_W - 8) * (t < .5f ? 4 * t*t*t : 1 - 4 * u*u*u);
    } else {
        float t = 2 * c;
        float reveal = 1 - t*t*t;
        h = 2 + (LCD_H - 2) * reveal;
        opacity = 255 * LV_MIN(1.f, (1 - reveal) / .65f);
    }
    int opening = c >= .5f ? 0 : h;
    lv_obj_set_height(mask_top, (LCD_H - opening) / 2);
    lv_obj_set_y(mask_bottom, (LCD_H - opening) / 2 + opening);
    lv_obj_set_size(beam, w, h);
    lv_obj_set_pos(beam, (LCD_W - w) / 2, (LCD_H - h) / 2);
    lv_obj_set_style_bg_opa(beam, opacity, 0);
    if (boot_ms == BOOT_MS) {
        lv_obj_add_flag(mask_top, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(mask_bottom, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(beam, LV_OBJ_FLAG_HIDDEN);
    }
    return boot_ms < BOOT_MS;
}

bool screen_step(unsigned elapsed_ms) {
    int dt = LV_MIN(elapsed_ms, MAX_DT_MS);
    bool moving = boot_step(dt);
    moving |= status_step(dt);
    for (int i = 0; i < FIELDS; ++i) moving |= roll_step(&rolls[i], dt);
    return moving;
}

// LVGL 9.2 scales LV_CHART_POINT_NONE before checking for gaps.
static void draw_chart(lv_event_t *event) {
    lv_area_t area;
    lv_obj_get_coords(chart, &area);
    lv_layer_t *layer = lv_event_get_layer(event);
    lv_draw_line_dsc_t line;
    lv_draw_line_dsc_init(&line);
    line.color = lv_color_hex(RULE);
    for (int i = 0; i <= 2; ++i) {
        line.p1.x = area.x1;
        line.p2.x = area.x2;
        line.p1.y = line.p2.y = area.y1 + i * (area.y2 - area.y1) / 2;
        lv_draw_line(layer, &line);
    }
    if (previous != IDLE && previous != GENERATING && previous != READING) return;
    int32_t peak = 1;
    for (int i = 0; i < HISTORY; ++i) peak = LV_MAX(peak, history[i]);
    line.color = lv_color_hex(previous == IDLE ? FG_2 : ACCENT);
    line.width = 2;
    for (int i = 0; i < HISTORY; ++i) {
        if (history[i] < 0) continue;
        line.p2.x = area.x1 + i * (area.x2 - area.x1) / (HISTORY - 1);
        line.p2.y = area.y2 - 1 - history[i] * (area.y2 - area.y1 - 4) / peak;
        if (i && history[i - 1] >= 0) lv_draw_line(layer, &line);
        line.p1 = line.p2;
    }
}

static lv_color_t rate_color(const metrics_t *m) {
    bool active = m->state == GENERATING || (m->state == READING && m->rate > 0);
    if (!active || m->rate < 0) return lv_color_hex(FG);
    // Basalt's live speed scale starts at 56% of its heat gradient.
    float top = fmaxf(400, 100 * ceilf(fmaxf(m->best_rate, m->rate) * 1.1f / 100));
    float t = fmaxf(.56f, m->rate / top);
    if (t < .64f)
        return lv_color_mix(lv_color_hex(EMBER), lv_color_hex(0xB8401A), lroundf((t - .48f) * 255 / .16f));
    if (t < .82f)
        return lv_color_mix(lv_color_hex(HOT), lv_color_hex(EMBER), lroundf((t - .64f) * 255 / .18f));
    return lv_color_mix(lv_color_hex(PEAK), lv_color_hex(HOT), lroundf((t - .82f) * 255 / .18f));
}

bool screen_show(const metrics_t *m) {
    static int last_count = -1, notice;
    static uint32_t completed_at;
    const state_t state = m->state;
    bool live = state >= IDLE && state <= UNLOADED;
    bool completed = state == IDLE && last_count >= 0 && m->requests > last_count;
    int old_notice = notice;
    if (completed) {
        notice = m->requests - last_count;
        completed_at = lv_tick_get();
    } else if (state != IDLE || m->requests != last_count || lv_tick_elaps(completed_at) >= 1800) {
        notice = 0;
    }
    last_count = live ? m->requests : -1;
    if (previous != (int)state || notice != old_notice) show_status(state, notice);
    if (previous != (int)state || memcmp(history, m->history, sizeof(history))) {
        memcpy(history, m->history, sizeof(history));
        lv_obj_invalidate(chart);
    }
    if (previous != (int)state) {
        previous = state;
        lv_label_set_text(caption, state == IDLE ? "LAST DECODE" : state == READING ? "PREFILL" :
                          state == LOADING ? "MODEL LOAD" : "DECODE");
        lv_label_set_text(counter, state == IDLE ? "LAST OUT" : state == READING ? "INPUT" : "OUTPUT");
        lv_label_set_text(unit, state == LOADING ? "%" : "tok/s");
        lv_obj_set_style_text_color(duration, lv_color_hex(state == IDLE ? FG_3 : ACCENT), 0);
    }
    const char *name = live && m->model[0] ? m->model : "Basalt";
    if (strcmp(name, lv_label_get_text(model))) lv_label_set_text(model, name);

    char value[24] = "";
    if ((state == IDLE || state == READING || state == GENERATING) && m->seconds >= 0) {
        if (m->seconds < .1f) strcpy(value, "<0.1s");
        else if (m->seconds < 100) snprintf(value, sizeof(value), "%.1fs", m->seconds);
        else if (m->seconds < 3600) snprintf(value, sizeof(value), "%.0fs", m->seconds);
        else snprintf(value, sizeof(value), "%.1fh", m->seconds / 3600);
    }
    if (strcmp(value, lv_label_get_text(duration))) lv_label_set_text(duration, value);
    strcpy(value, "--");
    if (live && m->rate >= 0) {
        if (m->rate >= 999500) strcpy(value, "1M");
        else if (m->rate >= 9999.5f) snprintf(value, sizeof(value), "%.0fk", m->rate / 1000);
        else snprintf(value, sizeof(value), m->rate >= 999.95f || state == LOADING ? "%.0f" : "%.1f", m->rate);
    }
    lv_obj_set_x(unit, 17 + set_roll(RATE, value));
    lv_color_t color = rate_color(m);
    if (!lv_color_eq(lv_obj_get_style_text_color(rolls[RATE].clip, 0), color))
        lv_obj_set_style_text_color(rolls[RATE].clip, color, 0);
    if (live && m->tokens >= 0) {
        if (m->tokens >= 10000000) snprintf(value, sizeof(value), "%.0fM", m->tokens / 1e6);
        else if (m->tokens >= 1000000) snprintf(value, sizeof(value), "%.1fM", m->tokens / 1e6);
        else if (m->tokens >= 100000) snprintf(value, sizeof(value), "%.0fk", m->tokens / 1e3);
        else snprintf(value, sizeof(value), "%d", m->tokens);
    } else strcpy(value, "--");
    set_roll(TOKENS, value);
    if (live && m->active >= 0 && m->slots > 0 && m->active <= m->slots)
        snprintf(value, sizeof(value), "%d/%d", m->active, m->slots);
    else strcpy(value, "--");
    set_roll(SLOTS, value);
    const int values[] = { m->queued, m->gpu, m->vram, m->temp };
    const char *suffix[] = { "", "%", "%", "C" };
    for (int i = 0; i < 4; ++i) {
        if (live && values[i] >= 0) snprintf(value, sizeof(value), "%d%s", values[i], suffix[i]);
        else strcpy(value, "--");
        set_roll(QUEUE + i, value);
    }
    return completed;
}

void screen_init(void) {
    root = lv_screen_active();
    lv_obj_remove_style_all(root);
    lv_obj_remove_flag(root, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(root, lv_color_hex(BG), 0);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);
    const lv_font_t *small = &lv_font_montserrat_12;
    const lv_font_t *medium = &lv_font_montserrat_16;
    const int heights[] = {8, 18, 12, 6};
    const unsigned colors[] = {EMBER, ACCENT, HOT, PEAK};
    for (int i = 0; i < 4; ++i) {
        lv_obj_t *bar = box(root, 12 + 5 * i, 19 - heights[i] / 2, 3, heights[i], colors[i]);
        lv_obj_set_style_radius(bar, 2, 0);
    }
    model = label(root, 39, 9, medium, FG, "");
    lv_obj_set_size(model, 155, 22);
    lv_label_set_long_mode(model, LV_LABEL_LONG_DOT);
    badge = box(root, LCD_W, 7, 80, 24, PANEL);
    lv_obj_set_style_radius(badge, 12, 0);
    dot = box(badge, 9, 9, 6, 6, ACCENT);
    lv_obj_set_style_radius(dot, 3, 0);
    status = label(badge, 20, 4, small, ACCENT, "");
    box(root, 12, 38, 296, 1, RULE);

    caption = label(root, 12, 48, small, FG_2, "");
    lv_obj_set_style_text_letter_space(caption, 1, 0);
    duration = label(root, 114, 48, small, FG_3, "");
    lv_obj_set_width(duration, 48);
    lv_obj_set_style_text_align(duration, LV_TEXT_ALIGN_RIGHT, 0);
    init_roll(RATE, 10, 62, 128, &lv_font_montserrat_40, LV_TEXT_ALIGN_LEFT);
    unit = label(root, 0, 87, &lv_font_montserrat_14, FG_3, "");
    counter = label(root, 178, 48, small, FG_2, "");
    init_roll(TOKENS, 245, 45, 63, medium, LV_TEXT_ALIGN_RIGHT);

    chart = box(root, 178, 70, 130, 33, BG);
    lv_obj_add_event_cb(chart, draw_chart, LV_EVENT_DRAW_MAIN, NULL);

    box(root, 0, 116, LCD_W, 54, PANEL);
    box(root, 0, 116, LCD_W, 1, RULE);
    const char *titles[] = {"SLOTS", "QUEUE", "GPU", "VRAM", "TEMP"};
    for (int i = 0; i < 5; ++i) {
        int x = i * 64;
        if (i) box(root, x, 127, 1, 32, RULE);
        lv_obj_t *title = label(root, x, 123, small, FG_2, titles[i]);
        lv_obj_set_width(title, 64);
        lv_obj_set_style_text_align(title, LV_TEXT_ALIGN_CENTER, 0);
        init_roll(SLOTS + i, x + 2, 140, 60, &lv_font_montserrat_18, LV_TEXT_ALIGN_CENTER);
    }
    screen_show(&(metrics_t){ .state = WIFI });
    mask_top = box(root, 0, 0, LCD_W, LCD_H / 2, 0);
    mask_bottom = box(root, 0, LCD_H / 2, LCD_W, LCD_H / 2, 0);
    beam = box(root, LCD_W / 2, LCD_H / 2, 2, 2, PEAK);
    lv_obj_set_style_radius(beam, 4, 0);
}
