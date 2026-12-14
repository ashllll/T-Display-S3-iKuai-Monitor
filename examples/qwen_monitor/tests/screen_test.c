#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "lvgl.h"
#include "lcd_driver.h"
#include "screen.h"

static uint16_t frame[LCD_H][LCD_W], draw[40][LCD_W];

static void flush(lv_display_t *display, const lv_area_t *area, uint8_t *pixels) {
    assert(area->x1 >= 0 && area->y1 >= 0 && area->x2 < LCD_W && area->y2 < LCD_H);
    int bytes = lv_area_get_width(area) * 2;
    for (int y = area->y1; y <= area->y2; ++y, pixels += bytes)
        memcpy(&frame[y][area->x1], pixels, bytes);
    lv_display_flush_ready(display);
}

static FILE *video;

static bool has_color(int left, int top, int right, int bottom, unsigned rgb) {
    uint16_t color = lv_color_to_u16(lv_color_hex(rgb));
    for (int y = top; y < bottom; ++y)
        for (int x = left; x < right; ++x)
            if (frame[y][x] == color) return true;
    return false;
}

static bool tick(void) {
    lv_tick_inc(40);
    bool moving = screen_step(40);
    lv_refr_now(NULL);
    if (video) assert(fwrite(frame, sizeof(frame), 1, video) == 1);
    return moving;
}

static bool sample(const metrics_t *m, int frames) {
    bool completed = screen_show(m);
    bool moving = false;
    for (int i = 0; i < frames; ++i) moving = tick();
    assert(!moving);
    return completed;
}

static bool second(const metrics_t *m) {
    return sample(m, 25);
}

int main(int argc, char **argv) {
    lv_init();
    lv_display_t *display = lv_display_create(LCD_W, LCD_H);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_flush_cb(display, flush);
    lv_display_set_buffers(display, draw, NULL, sizeof(draw), LV_DISPLAY_RENDER_MODE_PARTIAL);
    screen_init();
    if (argc == 2) {
        video = fopen(argv[1], "wb");
        assert(video);
    }

    metrics_t m = { .state = IDLE, .model = "Qwen4-35B-A3B", .rate = 86.4f, .tokens = 1128,
                    .requests = 100, .seconds = 13.4f,
                    .active = 0, .slots = 2, .queued = 0, .gpu = 7, .vram = 82, .temp = 43 };
    for (int i = 8; i < 37; ++i) m.history[i] = 570 + (i * 83) % 270;
    assert(!screen_show(&m));
    assert(tick() && frame[0][0] == 0);
    for (int x = 0; x < 120; ++x) assert(frame[LCD_H / 2][x] == 0);
    for (int i = 1; i < 25; ++i) tick();
    assert(frame[0][0] == lv_color_to_u16(lv_color_hex(0x090B0D)));
    assert(frame[169][0] == lv_color_to_u16(lv_color_hex(0x0C0F12)));
    assert(has_color(10, 62, 100, 108, 0xE9ECEE));
    assert(has_color(178, 70, 308, 103, 0xA7B0B8));
    screen_show(&m);
    assert(!tick());
    m.state = READING;
    m.active = 1;
    m.rate = 1650;
    m.seconds = .8f;
    m.tokens = 3652;
    m.gpu = 94;
    memset(m.history, 0, sizeof(m.history));
    m.history[59] = 16500;
    second(&m);
    assert(has_color(10, 62, 100, 108, 0xFFC56D));
    assert(has_color(178, 70, 308, 103, 0xFF7A3D));
    m.state = GENERATING;
    m.tokens = 0;
    m.temp = 59;
    m.gpu = 97;
    memset(m.history, 0, sizeof(m.history));
    for (int i = 0; i < 10; ++i) {
        m.seconds += .5f;
        m.rate = 78.4f + .8f * i;
        m.tokens += (int)(m.rate / 2);
        m.temp++;
        m.gpu = 91 + (i * 5) % 9;
        for (int j = 0; j < HISTORY; ++j)
            m.history[j] = j < 7 ? 0 : j < 37 ? 350 + (j * 187) % 430 : j < 42 ? 0 : 690 + (j * 91) % 180;
        m.history[59] = m.rate * 10;
        assert(!sample(&m, 12 + i % 2));
    }
    assert(has_color(10, 62, 100, 108, 0xD55323));
    assert(has_color(195, 7, 308, 31, 0xFF7A3D));
    m.state = IDLE;
    m.active = 0;
    m.gpu = 4;
    m.history[59] = 0;
    ++m.requests;
    assert(second(&m));
    assert(has_color(195, 7, 308, 31, 0xA3B84B));
    assert(!second(&m));
    assert(!second(&m));
    static uint16_t idle_header[38][LCD_W];
    memcpy(idle_header, frame, sizeof(idle_header));
    // A complete request can fit between two idle samples.
    ++m.requests;
    m.seconds = .3f;
    m.tokens = 18;
    m.rate = 79.2f;
    assert(second(&m));
    assert(memcmp(idle_header, frame, sizeof(idle_header)));
    assert(!second(&m));
    assert(!second(&m));
    assert(!memcmp(idle_header, frame, sizeof(idle_header)));
    if (video) {
        assert(!fclose(video));
        video = NULL;
    }

    m.requests = 0;
    assert(!second(&m));
    m.requests = -1;
    assert(!second(&m));
    m.requests = 200;
    assert(!second(&m));
    m.state = GENERATING;
    m.rate = 256;
    second(&m);
    assert(has_color(10, 62, 100, 108, 0xF2662B));
    m.best_rate = 800;
    second(&m);
    assert(has_color(10, 62, 100, 108, 0xD55323));
    m.rate = 999.9f;
    m.tokens = 999999;
    m.gpu = m.vram = m.temp = 100;
    m.slots = m.active = 99;
    m.queued = 9999;
    m.history[0] = m.history[23] = m.history[59] = -1;
    second(&m);
    m.rate = 888.8f;
    screen_show(&m);
    assert(tick());
    second(&m);
    screen_show(&m);
    assert(!tick());
    for (state_t state = WIFI; state <= CONFIGURE; ++state) {
        m.state = state;
        second(&m);
        if (state == LOADING) assert(has_color(195, 7, 308, 31, 0xE9C341));
        if (state == OFFLINE) assert(has_color(195, 7, 308, 31, 0xD93A5B));
    }
    m.state = OFFLINE;
    second(&m);
    static uint16_t offline[LCD_H][LCD_W];
    memcpy(offline, frame, sizeof(frame));
    second(&(metrics_t){ .state = OFFLINE });
    assert(!memcmp(offline, frame, sizeof(frame)));
    m.state = IDLE;
    m.requests = 205;
    assert(!second(&m));
    assert(!memcmp(idle_header, frame, sizeof(idle_header)));
    lv_deinit();
    puts("screen OK");
}
