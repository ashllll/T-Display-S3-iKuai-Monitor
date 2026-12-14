# T-Display-S3 rp5 Monitor

基于 **LILYGO T-Display-S3（ESP32-S3）** 的树莓派网关小屏监控器。

家里的 Raspberry Pi 5 是网关：它同时是 `wan0` 出口、`lan0` 内网 DHCP/DNS、`proxy20` 代理 VLAN 的路由器，上面跑着 node_exporter、mihomo、dnsmasq。开发板无法直连这些只绑内网地址的服务，所以项目在 Pi 上放一个**只读聚合代理**（`agent/rp5-agent.py`），开发板每秒取一次 JSON，用 ESP-IDF + LVGL 9 显示健康度、代理状态与网关流量。本项目非树莓派官方产品。

![三页界面与无数据状态，合成数据](examples/rp5_widget/docs/preview.png)

预览由实际 LVGL 代码在主机渲染（同一份 `rp5_view.c`，合成数据），不是开发板照片。

## 组成

| 部分 | 位置 | 作用 |
|---|---|---|
| 采集代理 | [`agent/rp5-agent.py`](agent/rp5-agent.py) | Pi 上纯标准库 HTTP 服务，聚合 node_exporter / mihomo / dnsmasq / `/proc/net/dev`，只读 |
| 安装脚本 | [`agent/install-rp5-agent.sh`](agent/install-rp5-agent.sh) | 安装 `/usr/local/bin`、systemd 服务、nftables 放行 8799（幂等，需 root）|
| 设备固件 | [`examples/rp5_widget/`](examples/rp5_widget/README.md) | ESP-IDF + LVGL，1 Hz 拉 `/api/v1/status`，3 页 320×170 界面 |

## 硬件与交互

- ESP32-S3R8、16 MB Flash、8 MB OPI PSRAM。
- ST7789 170×320 LCD，8 位 i80 并口，横屏 320×170；不是 SPI 屏。
- GPIO0（BOOT）上一页、GPIO14 下一页；30 ms 消抖，60 秒无操作回第一页。
- Wi-Fi 断线重连并清空画面；请求失败指数退避；夜间（23:00–07:00）背光从日间的 45% 逐级降到 12%（每 100 ms 降一级，背光轴只有 16 级）。

## 三个页面

| 页面 | 显示内容 | 使用边界 |
|---|---|---|
| Health | 温度、1/5/15 分钟负载、CPU/内存（含进度条）、运行时间、磁盘占用、主频、代理进程运行时长、采集器状态 | 温度是 SoC `thermal_thermal_zone0`，不是机箱或风扇温度 |
| Proxy | 当前节点名、实测延迟、连接数、规则模式、mihomo 自身上下行速率、累计流量 | 速率是代理进程吞吐，不是 `wan0` 出口流量 |
| Gateway | `wan0` 收/发速率、最近 60 秒双曲线、LAN 与代理 VLAN 速率 | 是网卡字节速率，不等于运营商计费口径 |

速率单位统一为十进制 **kbps / Mbps / Gbps**：代理输出字节/秒，固件显示时乘 8。有效零值显示 `0`，缺失或过期显示 `--`。曲线横轴按真实采样时间定位，超过 10 秒的采样间隔断开连线。

延迟按阈值着色：< 300 ms 绿、< 800 ms 琥珀、其余红；温度 < 70 °C 绿、< 80 °C 琥珀、其余红。缺数据时显示 `--`，不会把缺失值画成 0。

界面有真实缓动，但模型是"传感器持续刷新的读数"而不是"一次性 A→B 动画"：每个数值是一条 Q16 定点指数趋近（τ=150 ms，1% 收敛约 691 ms，落在 1 秒采样周期内），α 按真实帧距查表（表覆盖到 128 ms；实机稳定态约 11–14 fps、帧距 72–91 ms），所以收敛快慢与帧率无关；数字、进度条和变色读同一个累加器，不会各走各的曲线。翻页 240 ms `ease_in_out` 侧向滑入 + 淡入（整屏位移两端速度必须为 0）。曲线以 1 秒一个点、约 4.6 px/s 左移，绘图区 272 px 每 220 ms 才走 1 px，所以只在像素真的变化时重绘；纵轴走 1-2-5 台阶，出现新峰值立刻放大、缩小走 4 步楼梯并要再确认一次，避免整条曲线随轴呼吸。

## 数据契约

`GET /api/v1/status` 返回一个 JSON 对象，四段：`agent`、`pi`、`gw`、`proxy`。每个数据族带自己的 `ok` 与 `age_s`；任何上游不可用时该族降级为“上次好值 + `ok:false` + `age_s`”，端点不返回 5xx。

```json
{"ts":1792768039,
 "agent":{"up_s":9,"version":"1","node_exporter":{"ok":true,"ms":44}},
 "pi":{"ok":true,"age_s":0,"cpu_pct":25,"mem_pct":15,"mem_used_kb":1230400,"temp_c":32.5,
       "load1":0.05,"load5":0.06,"load15":0.04,"uptime_s":344524,"disk_pct":9,"freq_mhz":2400},
 "gw":{"ok":true,"age_s":0,"leases":6,"wan_rx":848564,"wan_tx":437307,
       "lan_rx":13599,"lan_tx":8120,"px_rx":1200,"px_tx":900},
 "proxy":{"ok":true,"age_s":0,"mode":"rule","node":"BWB | HK 01","delay_ms":931,
          "conns":185,"down_bps":480222,"up_bps":274168,
          "down_total":82131411675,"up_total":18110322651}}
```

- 数值字段全是数字，缺失时省略或为 `null`；固件对每个字段做范围校验（CPU/内存/磁盘 0–100、温度 −20–150、延迟 1–600000 等），越界按缺失处理。
- `delay_ms` 为 0 表示“没有测量”，固件显示 `-- ms`。活跃节点没有 mihomo 测速历史时，代理会用 `/proxies/{name}/delay` 主动测一次（每节点 30 秒最多一次），所以第二页的延迟通常不会是空的。
- 温度来自 `node_hwmon_temp_celsius{chip="thermal_thermal_zone0"}`；node_exporter 没有 `node_thermal_zone_temp` 序列。
- 代理节点名取自活跃连接的 `chains` 首跳（排除 `DIRECT` 与组名），没有活跃连接时回退到 URLTest 组的 `now`。
- `down_bps` / `up_bps` 是 1 Hz 差分的字节/秒，`*_total` 是 mihomo 累计量；网关速率族由 `/proc/net/dev` 差分，不依赖 node_exporter。

`GET /health` 返回 `{"ok":true,"up_s":N,"version":"1"}`，供安装脚本与人工检查。

## 1. 在树莓派上安装代理

```bash
scp -r agent llll@192.168.0.117:~/
ssh llll@192.168.0.117 'sudo ~/agent/install-rp5-agent.sh'
curl -s http://192.168.0.117:8799/health        # 从开发板所在网段验证
```

脚本做四件事，都可重复执行：安装 `/usr/local/bin/rp5-agent.py`；写入 `rp5-agent.service`（`Restart=always`）；在 `/etc/nftables.conf` 的 SSH 放行行后面**插入**一条 `tcp dport 8799` 放行规则（先备份、`nft -c -f` 校验后再 `nft -f` 应用）；启动并 curl `/health`。

防火墙默认 `drop`，只对 `192.168.0.0/24` 放行 8799，与 SSH 同一来源限制；Pi 上其他服务端口仍然不对 Wi-Fi 侧开放。`docker ps`、`/etc/mihomo/config.yaml` 需要 root，脚本以 root 运行；agent 只读取 mihomo 的 `secret:` 行作为 `Authorization: Bearer`，不写日志、不回显。

## 2. 配置固件

```bash
cp examples/rp5_widget/src/config.example.h examples/rp5_widget/src/config.h
```

填写 `APP_WIFI_SSID`、`APP_WIFI_PASS`、`RP5_HOST`（Pi 的 IP）与 `RP5_PORT`（默认 8799）。`src/config.h` 已在 `.gitignore` 中，凭据只留在本地。`RP5_HOST` 只接受裸地址（不能带 scheme、路径或空格），配置非法时界面提示 `Check RP5_HOST / RP5_PORT`。

## 3. 构建与烧录

```bash
pio run -e t-display-s3 -d examples/rp5_widget
pio run -e t-display-s3 -d examples/rp5_widget -t upload --upload-port /dev/cu.usbmodemXXXX
pio device monitor -d examples/rp5_widget -b 115200
```

环境固定 PlatformIO `espressif32@6.7.0`、ESP-IDF 5.2.1、LVGL 9.2.2，目标 `t-display-s3`，不使用 Arduino 框架。串口日志每 30 秒打印一次 `rp5 uptime=… live=… heap=…`。

## 4. 主机测试与预览

```bash
python3 agent/test_rp5_agent.py          # 代理的指标解析/差分/降级
python3 tests/test_rp5_status_parser.py  # 真实 rp5_monitor.c 解析器 + 真实响应样本
python3 tests/test_rp5_scheduler.py      # 1 Hz 节拍、4 级退避、恢复、网络切换清零
python3 tests/render_rp5_ui.py           # 编译真实 rp5_view.c，输出到 /tmp/rp5-console-render/
```

`tests/render_rp5_ui.py` 用原生 LVGL 渲染真实界面并断言控件边界、翻页、空数据与曲线时间映射，产出的 PNG 就是本 README 顶部的预览。主机预览通过不等于实机通过：栈预算、背光、按键与 Wi-Fi 仍以真机为准。

## 已知边界

- 设备只看得到 agent；Pi 上的 node_exporter、prometheus、uptime-kuma 端口不对 Wi-Fi 侧开放，这是刻意的网络边界。
- agent 没有鉴权，安全性由“该网段可信 + 只读端点”承担；若网络里出现不可信设备，应先加 token 再暴露。
- 最近 60 秒曲线只保留 128 个点，设备重启或 Wi-Fi 切换后重新积累。
- 上游探测失败时界面显示上次好值与 `No data`，不会伪装成实时。

## 目录结构

- `agent/`：树莓派采集代理、安装脚本与主机测试。
- `examples/rp5_widget/`：PlatformIO/ESP-IDF 工程；`src/rp5_monitor.c`（HTTP + 解析）与 `src/rp5_view.c`（界面）分离。
- `tests/`：主机侧解析、调度与 LVGL 渲染测试。
- `plans/`：设计记录（本地，不入库）。

## 发布流程

开发目录保存真实 Wi-Fi 密码与设备信息，发布动作只在独立发布目录进行，规则见 [AGENTS.md](AGENTS.md)。
