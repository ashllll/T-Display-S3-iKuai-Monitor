#!/usr/bin/env python3
"""Self-check for agent/rp5-agent.py — parses a real-shaped Prometheus sample.

Run: python3 agent/test_rp5_agent.py
No network: the HTTP layer is replaced by a fixture.
"""
import importlib.util
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location("rp5_agent", HERE / "rp5-agent.py")
agent = importlib.util.module_from_spec(spec)
spec.loader.exec_module(agent)

HEAD = """# HELP node_cpu_seconds_total Seconds the CPUs spent in each mode.
# TYPE node_cpu_seconds_total counter
"""


def metrics(idle, user):
    lines = [HEAD]
    for cpu in ("0", "1"):
        lines.append('node_cpu_seconds_total{cpu="%s",mode="idle"} %d' % (cpu, idle))
        lines.append('node_cpu_seconds_total{cpu="%s",mode="user"} %d' % (cpu, user))
    lines += [
        "node_load1 0.16",
        "node_load5 0.2",
        "node_load15 0.18",
        "node_memory_MemAvailable_bytes 7175340032",
        "node_memory_MemTotal_bytes 8454012928",
        'node_hwmon_temp_celsius{chip="thermal_thermal_zone0",sensor="temp0"} 33.1',
        'node_hwmon_temp_celsius{chip="nvme_nvme0",sensor="temp1"} 25.85',
        'node_filesystem_avail_bytes{device="/dev/mmcblk0p2",mountpoint="/"} 2.2813618176e+11',
        'node_filesystem_size_bytes{device="/dev/mmcblk0p2",mountpoint="/"} 2.51609972736e+11',
        "node_boot_time_seconds 1.792423515e+09",
        'node_cpu_frequency_max_hertz{cpu="0"} 2.4e+09',
    ]
    return "\n".join(lines)


# --- metric parser
body = metrics(100, 20)
assert agent._metric(body, "node_load1") == 0.16
assert agent._metric(body, "node_cpu_seconds_total", mode="idle") == 200
assert agent._metric(body, "node_filesystem_avail_bytes", mountpoint="/") == 2.2813618176e+11
assert agent._metric(body, "node_filesystem_avail_bytes", mountpoint="/nonexistent") is None
assert agent._metric("node_x NaN\n", "node_x") is None

# --- pi snapshot (first sample: no previous counter, so no CPU number yet)
agent._get = lambda url, headers=None, timeout=None: metrics(100, 20).encode()
pi = agent.sample_pi()
assert pi["mem_pct"] == 15, pi["mem_pct"]
assert pi["temp_c"] == 33.1, pi["temp_c"]           # thermal chip only, not nvme
assert pi["load1"] == 0.16
assert pi["disk_pct"] == 9, pi["disk_pct"]
assert pi["freq_mhz"] == 2400
assert pi["uptime_s"] > 0
assert pi["cpu_pct"] is None, pi["cpu_pct"]

# --- pi snapshot (second sample: idle +2 of total +4 -> 50% busy)
time.sleep(0.01)
agent._get = lambda url, headers=None, timeout=None: metrics(101, 21).encode()
pi = agent.sample_pi()
assert pi["cpu_pct"] == 50, pi["cpu_pct"]

# --- gateway parsing (/proc/net/dev rows for wan0/lan0/proxy20 only)
import builtins
import io

real_open = builtins.open
PROC = (
    "Inter-|   Receive                                                |  Transmit\n"
    " face |bytes    packets errs drop fifo frame compressed multicast|"
    "bytes    packets errs drop fifo colls carrier compressed\n"
    "    lo: 9 1 0 0 0 0 0 0 9 1 0 0 0 0 0 0\n"
    "  wan0: 1000 1 0 0 0 0 0 0 500 1 0 0 0 0 0 0\n"
    "  lan0: 7000 1 0 0 0 0 0 0 300 1 0 0 0 0 0 0\n"
    "proxy20: 42 1 0 0 0 0 0 0 24 1 0 0 0 0 0 0\n"
)


def fake_open(path, *args, **kwargs):
    if path == "/proc/net/dev":
        return io.StringIO(PROC)
    return real_open(path, *args, **kwargs)


agent._prev.clear()
builtins.open = fake_open
try:
    gw = agent.sample_gw()
finally:
    builtins.open = real_open

assert gw["wan_rx"] == 0, gw["wan_rx"]          # first sample establishes the baseline
assert gw["lan_tx"] == 0
assert gw["px_rx"] == 0
assert gw["leases"] == 0                        # no lease file on this host

# --- delta accounting (1 kB over 1 s -> ~1000 B/s)
time.sleep(0.02)
builtins.open = fake_open
try:
    agent._prev["wan0_rx"] = (time.monotonic() - 1.0, 0)
    gw = agent.sample_gw()
finally:
    builtins.open = real_open
assert 900 < gw["wan_rx"] < 1100, gw["wan_rx"]

# --- proxy snapshot: active node comes from live connection chains
PROXIES = {"proxies": {
    "GLOBAL": {"type": "Selector", "now": "DIRECT"},
    "Auto": {"type": "URLTest", "now": "Fallback Node"},
    "DIRECT": {"type": "Direct", "history": []},
    "BWB | CN丨香港01": {"type": "Vmess", "history": [{"delay": 88}, {"delay": 222}]},
}}


def fake_mihomo(path, timeout=None):
    if "/delay?" in path:
        return {"delay": 111}
    if path == "/connections":
        return {"downloadTotal": 1000, "uploadTotal": 500, "connections": [
            {"chains": ["BWB | CN丨香港01", "Auto"]},
            {"chains": ["BWB | CN丨香港01", "Auto"]},
            {"chains": ["DIRECT"]},
        ]}
    if path == "/proxies":
        return PROXIES
    if path == "/configs":
        return {"mode": "rule"}
    raise AssertionError(path)


agent._mihomo = fake_mihomo
agent._prev.clear()
agent._meta["at"] = -1e9
proxy = agent.sample_proxy()
assert proxy["node"] == "BWB | CN丨香港01", proxy["node"]   # not DIRECT, not the group
assert proxy["delay_ms"] == 222, proxy["delay_ms"]          # newest history sample
assert proxy["conns"] == 3
assert proxy["mode"] == "rule"
assert proxy["down_bps"] == 0                               # cumulative, first sample
assert "at" not in proxy

# --- proxy fallback when nothing is proxied: URLTest group's current pick
def idle_mihomo(path, timeout=None):
    if "/delay?" in path:
        return {"delay": 240}
    if path == "/connections":
        return {"downloadTotal": 0, "uploadTotal": 0, "connections": [{"chains": ["DIRECT"]}]}
    if path == "/proxies":
        return PROXIES
    if path == "/configs":
        return {"mode": "global"}
    raise AssertionError(path)


agent._mihomo = idle_mihomo
agent._meta["at"] = -1e9
proxy = agent.sample_proxy()
assert proxy["node"] == "Fallback Node", proxy["node"]
assert proxy["delay_ms"] == 240, proxy["delay_ms"]          # probed: no history for that node
assert proxy["mode"] == "global"

# --- probe results are cached: a second sample inside DELAY_CACHE_S must not probe
probes = []
def counting_mihomo(path, timeout=None):
    if "/delay?" in path:
        probes.append(path)
        return {"delay": 120}
    return idle_mihomo(path, timeout)

agent._mihomo = counting_mihomo
agent._delay_cache.clear()
agent._meta["at"] = -1e9
first = agent.sample_proxy()
second = agent.sample_proxy()
assert first["delay_ms"] == 120 and second["delay_ms"] == 120, (first, second)
assert len(probes) == 1, probes

# --- a failing probe keeps the last known value instead of dropping to null
def failing_mihomo(path, timeout=None):
    if "/delay?" in path:
        raise OSError("probe timeout")
    return idle_mihomo(path, timeout)

agent._mihomo = failing_mihomo
agent._delay_cache["Fallback Node"] = (time.monotonic() - agent.DELAY_CACHE_S - 1, 240)
agent._meta["at"] = -1e9
assert agent.sample_proxy()["delay_ms"] == 240

# --- composition shape (gw stubbed: macOS has no /proc/net/dev)
agent.sample_gw = lambda: {"ok": True, "age_s": 0, "leases": 6, "wan_rx": 1, "wan_tx": 2,
                           "lan_rx": 3, "lan_tx": 4, "px_rx": 5, "px_tx": 6}
snap = agent.snapshot()
assert set(snap) == {"ts", "agent", "pi", "gw", "proxy"}, set(snap)
assert "scrape_ms" not in snap["pi"]
assert set(snap["agent"]) == {"up_s", "version", "node_exporter"}
for key in ("wan_rx", "wan_tx", "lan_rx", "lan_tx", "px_rx", "px_tx", "leases"):
    assert key in snap["gw"], key

# --- degraded path: a dead source must still answer 200 with ok:false
agent._last_good.clear()
good_pi = lambda: {"ok": True, "age_s": 0, "cpu_pct": 7, "scrape_ms": 3}
agent.sample_pi = good_pi
agent.snapshot()
agent.sample_pi = lambda: (_ for _ in ()).throw(RuntimeError("node_exporter gone"))
snap = agent.snapshot()
assert snap["pi"]["ok"] is False, snap["pi"]
assert snap["pi"]["cpu_pct"] == 7, snap["pi"]      # last good values survive
assert snap["agent"]["node_exporter"]["ok"] is False
assert snap["pi"]["age_s"] is not None

print("all rp5-agent checks passed")
