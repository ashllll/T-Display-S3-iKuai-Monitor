#!/usr/bin/env python3
"""Compile the real rp5 status parser with SDK cJSON and address/UB sanitizers.

The C parser is sliced out of rp5_monitor.c by anchor, so this test always
exercises shipping code rather than a copy. A real agent response
(tests/fixtures/rp5_status.json, captured from rp5) is one of the inputs.
"""
import json
import os
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "examples/rp5_widget/src"
FIXTURE = ROOT / "tests/fixtures/rp5_status.json"

source = (SRC / "rp5_monitor.c").read_text()
start = source.index("// Pure typed JSON helpers")
end = source.index("static void mark_failed(")
parser = source[start:end]

STUBS = r'''
#include <assert.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cJSON.h"
#include "rp5_monitor.h"
'''

CHECKS = r'''
static char *read_all(const char *path) {
    FILE *f = fopen(path, "rb");
    assert(f);
    char *buf = calloc(65536, 1);
    assert(buf);
    size_t n = fread(buf, 1, 65535, f);
    assert(n > 0);
    fclose(f);
    return buf;
}

int main(int argc, char **argv) {
    assert(argc == 2);
    char *real = read_all(argv[1]);
    rp5_sys_t sys; rp5_proxy_t proxy; rp5_gw_t gw;

    /* --- the live agent response parses completely */
    assert(parse_status(real, &sys, &proxy, &gw));
    assert(sys.ok && proxy.ok && gw.ok);
    assert(sys.agent_valid && sys.ex_valid && sys.ex_ok && sys.ex_ms < 60000);
    assert(sys.cpu_valid && sys.cpu_pct >= 0 && sys.cpu_pct <= 100);
    assert(sys.mem_valid && sys.mem_pct > 0 && sys.mem_pct <= 100);
    assert(sys.temp_valid && sys.temp_c > 0 && sys.temp_c < 100);
    assert(sys.load_valid && sys.load1 >= 0);
    assert(sys.uptime_valid && sys.uptime_s > 0);
    assert(sys.disk_valid && sys.disk_pct >= 0 && sys.disk_pct <= 100);
    assert(sys.freq_valid && sys.freq_mhz > 0);
    assert(proxy.node_valid && strcmp(proxy.node, "DIRECT") != 0);
    assert(proxy.delay_valid == (proxy.delay_ms > 0));
    assert(strlen(proxy.mode) > 0);
    assert(gw.leases_valid && gw.leases > 0);
    assert(gw.wan_rx >= 0 && gw.wan_tx >= 0);

    /* --- nulls and zeros must not become fake numbers */
    assert(parse_status("{\"pi\":{\"ok\":false,\"cpu_pct\":null,\"mem_pct\":null,"
                        "\"temp_c\":null,\"load1\":null,\"uptime_s\":null},"
                        "\"proxy\":{\"ok\":false,\"node\":\"\",\"delay_ms\":null},"
                        "\"gw\":{\"ok\":false},\"agent\":{\"node_exporter\":{\"ok\":false}}}",
                        &sys, &proxy, &gw));
    assert(!sys.ok && !sys.cpu_valid && !sys.mem_valid && !sys.temp_valid);
    assert(!sys.load_valid && !sys.uptime_valid && !sys.disk_valid);
    assert(!sys.ex_ok && sys.ex_valid);
    assert(!proxy.ok && !proxy.node_valid && !proxy.delay_valid);
    assert(!gw.ok && !gw.leases_valid);

    /* --- out-of-range values are rejected, not clamped into view */
    assert(parse_status("{\"pi\":{\"ok\":true,\"cpu_pct\":140,\"mem_pct\":-3,"
                        "\"temp_c\":900,\"disk_pct\":101,\"load1\":-1},"
                        "\"gw\":{\"wan_rx\":-5,\"leases\":-1}}",
                        &sys, &proxy, &gw));
    assert(!sys.cpu_valid && !sys.mem_valid && !sys.temp_valid && !sys.disk_valid);
    assert(!sys.load_valid);
    assert(sys.ok);                       /* the family flag is independent */
    assert(gw.wan_rx == 0 && !gw.leases_valid);

    /* --- a delay of 0 means "no measurement", not "0 ms" */
    assert(parse_status("{\"proxy\":{\"ok\":true,\"delay_ms\":0,\"conns\":7}}",
                        &sys, &proxy, &gw));
    assert(!proxy.delay_valid && proxy.conns == 7);

    /* --- percentages given as strings are refused (the agent sends numbers) */
    assert(parse_status("{\"pi\":{\"cpu_pct\":\"12\"}}", &sys, &proxy, &gw));
    assert(!sys.cpu_valid);

    /* --- malformed input never yields a half-valid snapshot */
    assert(!parse_status("{\"pi\":{\"cpu_pct\":", &sys, &proxy, &gw));
    assert(!parse_status("[]", &sys, &proxy, &gw));
    assert(!parse_status("null", &sys, &proxy, &gw));

    /* --- unknown keys are ignored instead of rejected */
    assert(parse_status("{\"pi\":{\"ok\":true,\"cpu_pct\":5,\"future_field\":1},"
                        "\"unexpected\":{\"x\":[1,2,3]}}", &sys, &proxy, &gw));
    assert(sys.cpu_valid && sys.cpu_pct == 5);

    puts("PASS: rp5 status parser (live fixture, nulls, ranges, zero delay, malformed)");
    return 0;
}
'''

if os.environ.get("CJSON_DIR"):
    cjson_dir = Path(os.environ["CJSON_DIR"])
else:
    packages = Path(os.environ.get("PLATFORMIO_CORE_DIR", Path.home() / ".platformio")) / "packages"
    candidates = sorted(packages.glob("framework-espidf*/components/json/cJSON/cJSON.c"))
    if not candidates:
        sys.exit("Set CJSON_DIR to the SDK directory containing cJSON.c and cJSON.h")
    cjson_dir = candidates[0].parent

include = SRC if (SRC / "rp5_monitor.h").exists() else SRC
with tempfile.TemporaryDirectory(prefix="rp5-parser-test-") as tmp:
    c_file = Path(tmp) / "parser.c"
    binary = Path(tmp) / "parser"
    c_file.write_text(STUBS + parser + CHECKS)
    cc = ["cc", "-std=c11", "-O1", "-g",
          "-fsanitize=address,undefined", "-fno-omit-frame-pointer",
          "-Wall", "-Wextra", "-Wno-unused-parameter",
          f"-I{SRC}", f"-I{cjson_dir}",
          str(c_file), str(cjson_dir / "cJSON.c"), "-lm", "-o", str(binary)]
    subprocess.run(cc, check=True)
    subprocess.run([str(binary), str(FIXTURE)], check=True)
