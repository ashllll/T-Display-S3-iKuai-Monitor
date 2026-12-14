#!/usr/bin/env python3
"""Compile the real rp5 poll task (plus commit/mark_failed) under a fake clock.

Checks the scheduler contract without hardware: 1 Hz cadence, exponential
backoff capped at four steps, recovery after a good reply, full state reset
after a Wi-Fi change, and a curve that only advances on usable gateway data.
"""
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "examples/rp5_widget/src"

monitor = (SRC / "rp5_monitor.c").read_text()


def function(source, signature):
    return source[source.index(signature):].split("\n}", 1)[0] + "\n}\n"


stubs = r'''
#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "rp5_monitor.h"
#define xSemaphoreTake(...) ((void)0)
#define xSemaphoreGive(...) ((void)0)
#define MALLOC_CAP_SPIRAM 1
#define MALLOC_CAP_8BIT 2
#define BUF_SZ 8192
#define portMAX_DELAY 0
#define pdMS_TO_TICKS(x) (x)
#define RP5_LINK_ONLINE 1
#define RP5_LINK_NETWORK_ERROR 2
#define RP5_LINK_HTTP_ERROR 5
#define RP5_LINK_TIMEOUT 4
static int s_mux = 1;
static rp5_sys_t s_sys;
static rp5_proxy_t s_proxy;
static rp5_gw_t s_gw;
static rp5_curve_t s_curve;
static volatile uint32_t s_last_ok_ts;
static volatile int s_link_state = RP5_LINK_NETWORK_ERROR;
static volatile bool s_network_changed;
static int64_t now_us = 1000000;
static int64_t deadline_us = 200000000;
static int http_discards;
static int64_t calls[256];
static int call_count;
static int fail_mode;      /* 0 = healthy, n > 0 = n failing replies */
static bool gw_ok = true;
static jmp_buf done;

static void discard_http_client(void) { http_discards++; }
static uint32_t now_sec(void) { return (uint32_t)(now_us / 1000000); }
static int64_t esp_timer_get_time(void) { return now_us; }
static void vTaskDelete(void *arg) { (void)arg; abort(); }
static void vTaskDelay(int ms) {
    now_us += (int64_t)ms * 1000;
    if (now_us >= deadline_us) longjmp(done, 1);
}
static void *heap_caps_malloc(size_t n, int caps) { (void)caps; return malloc(n); }
static bool api_get(char *buf, int cap) {
    (void)buf; (void)cap;
    if (call_count < 256) calls[call_count] = now_us / 1000;
    call_count++;
    now_us += 20000;                     /* a 20 ms round trip */
    if (fail_mode > 0) { fail_mode--; s_link_state = RP5_LINK_TIMEOUT; return false; }
    s_link_state = RP5_LINK_ONLINE;
    return true;
}
static bool parse_status(const char *json, rp5_sys_t *sys, rp5_proxy_t *proxy, rp5_gw_t *gw) {
    (void)json;
    memset(sys, 0, sizeof(*sys));
    memset(proxy, 0, sizeof(*proxy));
    memset(gw, 0, sizeof(*gw));
    sys->ok = proxy->ok = sys->cpu_valid = true;
    gw->ok = gw_ok;
    gw->wan_rx = (uint32_t)call_count;
    return true;
}
'''

code = stubs + function(monitor, "static void mark_failed(") + "\n" + \
    function(monitor, "static void commit(") + "\n" + \
    function(monitor, "static void poll_task(")

code += r'''
static void reset_trace(void) { call_count = 0; http_discards = 0; }
static int64_t gap(int i) { return calls[i] - calls[i - 1]; }
/* The cadence timer starts after the round trip, so a gap is the wait plus the
   simulated 20 ms request, never the bare interval. */
static bool near(int64_t value, int64_t expected) {
    return value >= expected && value <= expected + 100;
}

int main(void) {
    char *buf = heap_caps_malloc(BUF_SZ, MALLOC_CAP_SPIRAM);

    /* Healthy link: exactly one request per second, curve advances each time. */
    now_us = 1000000; deadline_us = 12000000; fail_mode = 0; gw_ok = true; reset_trace();
    s_curve = (rp5_curve_t){0};
    if (!setjmp(done)) poll_task(buf);
    assert(call_count >= 5);
    for (int i = 1; i < call_count; i++) assert(near(gap(i), 1000));
    assert(s_curve.n == call_count && s_curve.head == call_count);
    assert(s_curve.down[0] == 1 && s_curve.down[call_count - 1] == (uint32_t)call_count);

    /* The ring keeps the newest 128 samples and wraps its head. */
    now_us = 1000000; deadline_us = 140000000; fail_mode = 0; gw_ok = true; reset_trace();
    s_curve = (rp5_curve_t){0};
    if (!setjmp(done)) poll_task(buf);
    assert(call_count > RP5_CURVE_MAX);
    assert(s_curve.n == RP5_CURVE_MAX);
    assert(s_curve.head == call_count % RP5_CURVE_MAX);
    assert(s_curve.down[(call_count - 1) % RP5_CURVE_MAX] == (uint32_t)call_count);

    /* Gateway family degraded: the sampler keeps running but the chart stops. */
    now_us = 1000000; deadline_us = 12000000; fail_mode = 0; gw_ok = false; reset_trace();
    s_curve = (rp5_curve_t){0};
    if (!setjmp(done)) poll_task(buf);
    assert(call_count >= 2);
    assert(s_curve.n == 0);
    assert(s_link_state == RP5_LINK_ONLINE);

    /* Four failures back off 4 s, 8 s, 16 s, then 32 s repeatedly. */
    now_us = 1000000; deadline_us = 200000000; fail_mode = 100; gw_ok = true; reset_trace();
    if (!setjmp(done)) poll_task(buf);
    assert(call_count >= 5);
    assert(near(gap(1), 4000));
    assert(near(gap(2), 8000));
    assert(near(gap(3), 16000));
    assert(near(gap(4), 32000));
    if (call_count > 5) assert(near(gap(5), 32000));
    assert(s_link_state == RP5_LINK_TIMEOUT);

    /* One good reply after failures returns to the 1 Hz cadence. */
    now_us = 1000000; deadline_us = 30000000; fail_mode = 2; gw_ok = true; reset_trace();
    s_curve = (rp5_curve_t){0};
    if (!setjmp(done)) poll_task(buf);
    assert(call_count >= 4);
    assert(near(gap(1), 4000) && near(gap(2), 8000));
    assert(near(gap(3), 1000) && near(gap(4), 1000));
    assert(s_curve.n >= 2);

    /* A Wi-Fi change clears every family, retires the HTTP handle and retries now.
       The reply after the reset is made to fail so no commit can mask the clear. */
    now_us = 1000000; deadline_us = 8000000; fail_mode = 0; gw_ok = true; reset_trace();
    if (!setjmp(done)) poll_task(buf);
    s_network_changed = true;
    s_curve = (rp5_curve_t){.n = 7, .head = 9};
    memset(&s_sys, 0xff, sizeof(s_sys));
    int discards = http_discards;
    call_count = 0;
    fail_mode = 1;
    deadline_us = 6000000;
    if (!setjmp(done)) poll_task(buf);
    assert(http_discards > discards);
    assert(call_count == 1);            /* retried immediately, not after 1 s */
    assert(s_curve.n == 0 && s_curve.head == 0);
    assert(s_sys.cpu_valid == false && s_proxy.ok == false && s_gw.ok == false);

    puts("PASS: rp5 scheduler 1 Hz cadence, 4-step backoff, recovery, network reset, curve gating");
    return 0;
}
'''
with tempfile.TemporaryDirectory(prefix="rp5-scheduler-test-") as tmp:
    c_file = Path(tmp) / "sched.c"
    binary = Path(tmp) / "sched"
    c_file.write_text(code)
    subprocess.run(["cc", "-std=c11", "-O1", "-g", "-fsanitize=address,undefined",
                    "-fno-omit-frame-pointer", "-Wall", "-Wextra", "-Wno-unused-parameter",
                    f"-I{SRC}", str(c_file), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
