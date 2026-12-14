## 2026-10-24 — 动效模型换成时间常数，并修掉三处只有亮度问题的颜色

- 数值/进度条不再是"每 100 ms 重启一次的 320 ms 定时长动画"（1 Hz 采样下那条动画永远跑不完就被删掉重来），改为每条一个 Q16 定点指数趋近：τ=150 ms、α 按真实帧距查 1 ms 分辨率的表，收敛时间与帧率无关；数字、条宽、变色读同一个累加器。新增死区（CPU/内存 2、温度 0.5 °C、延迟 10 ms）与 0.5 最小位落位，避免 1 Hz 抖动被放大成持续运动。
- 修掉三个真实缺陷：旧实现用"值为负"当无数据哨兵，−12.5 °C 会被吞成 `--`；`delay_ms` 上限 600000 ms 在 int32 的 Q16 里会溢出，现饱和到 9999 ms；退回 `--` 时没有让"已画出的量化值"失效，恢复数据后可能跳过一次重绘。
- 曲线重绘从每帧改为门控在真正会改变光栅的量（整数滚动量、纵轴、最新采样）：272 px / 60 s 每 220 ms 才移动 1 px，其余帧画的是同一张图。绘图区宽度只查一次布局。
- 纵轴改为 1-2-5 台阶（向上取整，保证 `step×4 ≥ 峰值` 不裁顶）+ 最低 1 Mbps 顶；放大瞬时、缩小走 4 步 ×100 ms 楼梯并要求连续两次采样确认。水平网格线从 4 条改为 3 条，使每条线都落在整数台阶上。
- 翻页动画合并为一条同时驱动位移与淡入的 `ease_in_out` 240 ms（原来两条不同参数的动画同屏，会走偏）。
- 颜色：图表网格 `#30343A` 对面板只有 1.37:1（承载刻度读数，不是装饰）→ `#454A52`；发射曲线 `#AC8CEB` 与接收 `#579AFF` 相对亮度 0.335 对 0.324，只差色相，低背光下并成一条 → `#C9A6FF`；页签选中图标与未选中同亮度 → `#8FC0FF` + 选中底色 `#22406B`。
- `CONFIG_FREERTOS_HZ` 100 → 1000：16 ms 刷新在 100 Hz tick 下被量化成 1 个 tick（10 ms），帧距在 10/20 ms 间交替，动效时钟跟着抖。
- 心跳日志的 `fps` 之前统计的是 i80 DMA 传输次数（局刷一个脏区一次），不是帧数；现由 `LV_EVENT_RENDER_READY` 计帧，`fps` 与 `i80_tx` 分列。
- 夜间降背光改为按 16 级逐级下降（每 100 ms 一级，最多 1.6 s）。升方向仍是瞬时：该脉冲式背光控制器升一级需要 15 个脉冲。
- 实机验收（烧录 + 串口）发现动效查表上限低于真实帧距：稳定态只有 11–14 fps（帧距 72–91 ms），而 `DT_MAX_MS` 是 64 ms，于是每一帧都被钳慢——α=0.346 而非真实 0.428，收敛到 1% 实测约 900 ms 而不是设计的 691 ms。表上限提到 128 ms（+256 B 常量），宿主测试的帧率无关断言加入 70 ms 与 100 ms 两档（旧上限下 70 ms 会读成 98% 而非 99%，能真的失败），并新增"超过表上限的帧距只变慢、绝不过冲"的断言。瓶颈定位：`sdkconfig` 的 CPU 停在 160 MHz（板卡定义 240 MHz，工程未显式设置），限制的是软件渲染而非 i80 总线；是否提到 240 MHz 取决于桌面 7×24 设备的发热取舍，未擅自更改。
- 其余验收结果：冷启动到 `got ip` 约 11 s（含首次 GET 在关联前失败并重试），稳定态 180 s 内 `heap` 只在 8449848–8450188 之间波动、无泄漏趋势，无复位/Fault；`fps` 与 `i80_tx` 分列后实测比值约 1:1.7，符合局刷一个脏区一次传输。串口日志含 SSID/IP/MAC，仅留在本地 `/tmp`，不进入仓库。屏幕观感与夜间逐级降背光仍需人眼确认。
- `tests/render_rp5_ui.py` 用统一仿真时钟驱动 `rp5_view_animate`，新增断言：1τ 走过 63%、5/16/20/70/100 ms 五种帧距在 700 ms 后读数一致、超过表上限的帧距不过冲、半个最小位直接落位、`nice_step` 恒 ≥ 输入、破折号与数字之间不互相滚动、负温度、延迟饱和、数字与条宽互相吻合、翻页中间帧确实在动。构建通过：RAM 28.2%、Flash 36.1%，无新增告警。

## 2026-10-23 — 延迟实测 + 真实缓动

- 代理延迟不再只靠 mihomo 的测速历史：活跃节点没有 `history` 时，代理用 `GET /proxies/{name}/delay?url=…/generate_204` 主动测一次（每节点 30 秒最多一次，失败保留上次值）。实机 `node=JP-Dedicated-P1-1 delay=111ms`，第二页不再显示 `-- ms`。
- 界面改成真实动画而不是逐帧重画：数值 320 ms 从旧值滚到新值、CPU/内存条 `ease_out` 增长到目标宽度、翻页 190 ms 侧向滑入 + 淡入（`lv_anim_path_ease_out`，位移用 `translate_x` 以免触发整屏布局）。曲线窗口 120 s → 60 s，约 4.6 px/s，1 Hz 采样也能看出连续流动。
- `tests/render_rp5_ui.py` 现在用 `lv_tick_inc` + `lv_timer_handler` 推进时间，断言滚动中间态（25% → 80%）、条宽增长到 `80*1.26`、翻页位移 34 px 收回 0、空数据时条宽归零；空数据截图也改为等待动画落定后再拍。
- `main.c` 30 秒心跳增加 `node` / `delay` / `conns` 三个字段，只接串口即可判断代理侧延迟是否有效。

## 2026-10-23 — 重构为树莓派网关监控（rp5-agent）

- 目标改为监控树莓派 5 网关：新增 `agent/rp5-agent.py`（纯标准库只读聚合服务，0.0.0.0:8799，聚合 node_exporter / mihomo / dnsmasq / `/proc/net/dev`），`/api/v1/status` 返回 `agent`/`pi`/`gw`/`proxy` 四段 JSON，逐族 `ok`+`age_s`，上游失败降级为上次好值，不返回 5xx。
- `agent/install-rp5-agent.sh`：幂等安装到 `/usr/local/bin` + systemd（`Restart=always`），在 `/etc/nftables.conf` 的 SSH 放行行后插入 `tcp dport 8799` 规则（默认 drop 策略下只放行 `192.168.0.0/24`），备份、`nft -c -f` 校验后应用；实测服务自启、NRestarts=0，Mac 同网段 curl 200 / 582 B / 20 ms。
- 代理修正：后台 1 Hz 采样线程让首个请求即有意义；节点名改为活跃连接 `chains` 首跳的众数（排除 `DIRECT` 与组名），避免取到选择器名；`/proxies`、`/configs` 降到 5 秒一次。
- 固件改为三页 320×170 控制台：`rp5_monitor.c/h`（HTTP + 校验 + 快照 + 128 点曲线 + 2/4/8/16/32 秒退避 + 网络切换清零）与 `rp5_view.c/h`（Health / Proxy / Gateway），删除 `unifi_*`、`ikuai_*` 数据层与证书模板，清除 `config.h` 里的 iKuai 残留键。
- 界面取舍：温度/负载/CPU/内存/运行时间/磁盘/主频/采集器状态一页；代理节点、延迟、连接数、模式、累计流量一页；`wan0` 速率与 60 秒曲线一页。缺字形字符（`°`、`·`）替换为 `C` 与 `|`，页脚承载 IP 与租约数，避免与页区重叠。
- 测试重建：`tests/test_rp5_status_parser.py`（真实解析器 + 真实响应样本，ASan/UBSan）、`tests/test_rp5_scheduler.py`（1 Hz 节拍、4 级退避、恢复、曲线 gating、网络切换）、`tests/render_rp5_ui.py`（真实 LVGL 渲染 + 边界/翻页/空数据/曲线时间映射断言）；删除依赖 `unifi_monitor.c` 字符串切片的四个旧测试。
- 目录 `examples/ikuai_widget` → `examples/rp5_widget`，CMake 工程名 `t_display_s3_rp5_monitor`，文档与预览图同步更新（`docs/preview.png` 由真实 LVGL 渲染合成数据生成）。
- 构建通过：RAM 28.0%、Flash 36.0%。烧录与实机验收仍需单独确认。

## 2026-09-16 — HTTP 恢复、长时间运行与文档更新

- HTTP 设置/传输失败、网络变化和不完整响应后清理客户端，确保下次重试发送新 GET；响应头 EAGAIN 归类为超时。
- 保留正常连接复用、TLS 验证、认证状态和 429 冷却；增加实际 HTTP 包装函数的主机回归测试。
- UI 使用 64 位毫秒时钟，避免长时间运行回绕；旧 Ping 会话回调不能写入新网络历史。
- 更新五页界面、接口路径、速率单位、刷新/过期规则、配置与实机验收流程。
- 恢复/时序/解析测试与固件构建通过，实机烧录校验和启动采集通过；真实断网恢复与本轮相机验收仍待验证。

## 2026-09-12 — 曲线像素取整蠕动修复

- 复现旧算法在滚动时相邻顶点间距交替变化：每个点按时间差独立取整到像素，导致固定线段伸缩。
- 改为固定样本的绝对像素位置减去统一整数滚动偏移，横轴按内容像素宽度一一映射；同一历史线段形状不再随滚动改变。
- 新增实际 LVGL 像素坐标回归检查：旧代码失败，修复后通过。

## 2026-09-12 — 曲线时间轴回跳修复

- 新数据重绘与动画统一使用单调时钟的毫秒时间，取消重绘时截断到整秒造成的横向回跳。
- 增加交错执行动画、新样本刷新、下一动画帧的回归断言，确认同一历史点只向左移动。

## 2026-09-12 — 明确速率单位

- UI 比特速率标签统一为 kbps / Mbps / Gbps，避免 Mb/s 与 MB/s 在小屏上混淆；保留现有字节/秒到比特/秒的乘 8 换算。
- 渲染测试增加 12,500,000 byte/s → 100.0 Mbps 和 125,000,000 byte/s → 1.00 Gbps 断言。

## 2026-09-12 — Traffic 采集延迟

- 现场每秒请求 UCG Max statistics/latest 共 35 次：HTTP 约 38–194 ms，源心跳/速率每 10–11 秒才变化。
- 成功统计轮询改为从请求开始计时的 1 秒周期；扩展查询超时后立即恢复统计采集，不再额外等待 2 秒。保留失败退避及 429 冷却。
- 时序测试覆盖请求最小间隔及扩展超时后的恢复上限。该改动缩短固件附加延迟，不改变控制器统计生成周期。

## 2026-09-12 — 实机偏色与刷新修复

- ST7789 通道顺序由 BGR 改为板厂配置的 RGB，保留发送阶段字节交换。
- 数据显示检查周期 100 ms，可见曲线按真实时间每 50 ms 移动；批量写入曲线数组后统一刷新，保留缺测断线。
- 增加启动复位原因及每 30 秒运行时间/API 状态日志。
- 修复前读回指定板子的应用描述，发现其运行的是 10:00:40 编译的另一版 iKuai 固件，而非本项目先前的 UniFi 镜像；重新烧录本项目且哈希校验通过。
- 主机五页渲染、状态及毫秒时间轴断言、解析器及时序测试通过。烧录后捕获 180 秒日志，无二次启动/崩溃/看门狗复位，31–151 秒周期记录 API live=1、堆内存稳定。启动时联网前一次请求失败后恢复；外观与黑屏现象仍需实机确认。

## 2026-09-12 — UniFi 控制台结构重建与真实联调

- 用户确认后创建三年专用 API Key；到期日 2029-09-12，仅保存在 Git 忽略的本地配置中。
- 真实读取 UCG Max/AC Pro、设备统计、客户端与 WAN 定义，通过实际 C 解析器验证。UCG Max 未返回 gateway 特征，改用现场核实的 Integration UUID。
- 全面替换旧十页布局为五个功能视图：侧栏导航、应用标题、设备概览、设备列表、客户端列表、流量图、系统资源条。采用实际 UniFi Network 深色结构，删除旧大字仪表、重复速率页、圆点分页和逐帧平移曲线。
- 新 `unifi_view.c` 与硬件生命周期拆开；原生 LVGL 渲染直接编译同一份 UI。图表使用真实时间坐标、两分钟窗口和缺测断线；保留首帧亮屏、物理键和夜间背光。
- 验证：主机解析/时序测试、真实响应解析、五视图与故障态渲染、ESP32-S3 构建。未烧录，未做实机屏幕验收。

## 2026-09-12 — UniFi Network API 迁移

- 用 `unifi_monitor.c/h` 替换 iKuai 采集器；本地 HTTPS、X-API-Key、仅 GET，保持证书和主机名验证及禁止重定向。
- 自动发现唯一站点/网关，分页统计 AP；采集设备负载、CPU/MEM、上联 RX/TX、心跳、客户端及 WAN 配置名称。
- 按官方字段重写负载、客户端、AP 与 WAN 页；缺失温度、WAN 实时健康和流量明确不可用，停止无有效数据时的曲线滚动。
- 增加严格分页计数、过期心跳、429 等待与指数退避检查；密钥与信任证书在被 Git 忽略的本地配置中。
- 验证：固件构建、实际解析器与轮询主机测试、十页实际 LVGL 页面更新/渲染。真实密钥联调与硬件烧录仍待完成。

## 2026-09-12 — UniFi Network 浅色 UI

- 十页统一为白色内容区、浅灰背景、蓝色选中态、细分隔线与中性标签；删除斜体大数字、彩色胶囊和流星粒子。
- 使用 UniFi 官网字体栈中的开源后备字体 Lato，原生 12/20/32/48px，保留 SIL OFL 许可证。颜色与尺寸是小屏适配值。
- 图表同步改为白底及蓝/紫/灰三条轨道；清空缓冲区时填入正确 RGB565 底色，防止切页出现黑块。
- 保留 iKuai 数据来源、独立过期判定、首帧亮屏保护和物理双键导航；修正页脚与页码间距。
- 验证：ESP32-S3 PlatformIO release 构建、既有曲线/时序/解析回归、十页实际 LVGL 主机渲染及 100% / 速率单位边界。
- 预览为测试样本，未烧录，未声称实机屏幕验收或 UniFi API 接入。

# Changelog / 变更日志

## 2026-09-11 — 每秒零冗余重绘（渲染预算优化）

- 新增四个变更感知 UI 更新助手（文本/文字色/背景色/边框色）：内容未变化时直接返回，不再调用 `lv_label_set_text` 与样式写入；静止画面的每秒 tick 不再触发 LVGL 重绘与 i80 DMA 推送。
- 覆盖全部每秒热路径：`set_curve_state`、`refresh_source_label`、`set_ping_style`、`set_active_style`，以及 `pages_update`/`ui_update`（含 demo 分支）的所有动态标签与状态色；一次性构建路径保持直接设置。
- 收益：真机实测曲线曾低于 15 FPS（约 13.8，见 plans/005），每秒整屏文案重绘是抢占渲染预算的主要来源之一；本改动让每秒开销与实际变化量成正比，把 CPU 与总线预算还给曲线与流星动画。
- Validation: 主机回归测试通过；`pio run -e t-display-s3` 构建通过（RAM/Flash 数据见构建输出）；真机目检（静息帧率、标签首变更是否全部刷新）仍待进行。

## 2026-09-08 — Telemetry boundaries and sampling continuity

- 用 ESP-IDF 自带 cJSON 替换字符窗口/strstr 解析；系统、WAN、客户端和 AC 按真实对象边界取值，兼容空白、字段顺序和字符串转义，拒绝缺失、越界、非有限与非整数计数字段。保留 CPU/MEM 的合法百分号格式和温度 `NO DATA` 语义；解析树使用 PSRAM。
- ICMP 成功/超时独立入环，不依赖 HTTP 成功；最近 60 秒实际探测用于 LOSS/JIT，结果超过 3 秒或网络变化后不再显示旧 PING。
- 切页清空旧曲线并重新预热，避免把离开前的数据拼到当前时间；渲染跳时及系统有效性变化同样重新开始窗口。
- 主采样优先，扩展请求 socket 超时最多 700ms，失败按 6/12/24 秒退避；AC 开关与统计拆成两次请求，中间先执行主采样。扩展失败不覆盖主接口错误状态。socket 超时不是整个 HTTP 事务的硬截止时间，慢链路仍可能延迟采样。
- Build: `pio run -e t-display-s3` passed (RAM 91,372 bytes; Flash 1,179,577 bytes), with no compiler warnings in the build output.
- Validation: host parser checks and fake-time ICMP/scheduler/page-reset checks pass with AddressSanitizer/UBSan. Live response verification was attempted but the saved CLI session returned API error 3007 (invalid token). No router settings were changed; no flash or physical-screen acceptance was performed.

## 2026-08-28 — Restore CPU/memory percentage readings

- 修复上次字段有效性收紧引入的回归：iKuai 返回 `cpu: ["30.37%", ...]`、`memory.used: "64%"`，合法的 `%` 后缀不应导致 CPU/MEM 显示 `--`。
- CPU/内存继续校验数值范围及完整后缀，保留真实零值，拒绝空值、NaN、越界和尾随垃圾。百分号兼容不应用于温度；`cputemp: []` 仍显示 `NO DATA`。
- 新增直接编译固件 C 解析器的 35 项主机回归检查（含 AddressSanitizer/UBSan）：`python3 tests/test_system_health_parser.py`。附加 `--live` 可只读验证当前路由器系统响应，不保存路由器数据。
- Added a one-time CPU/memory value-and-validity runtime log. A successful HTTP response alone did not prove those fields were usable in the previous validation.
- Fixed valid percent-suffixed iKuai CPU/memory strings being rejected; retained strict bounds, missing-temperature semantics, and independent validity. Physical screen acceptance remains separate from parser/build/runtime checks.
- Validation: all 35 host cases passed; a live response parsed as CPU 34.33%, memory 64%, with no temperature sample. The Live application built (RAM 91,116 bytes, Flash 1,176,701 bytes), was written at `0x10000` with OpenOCD `Verify OK`, and logged `health telemetry ready: cpu=18.84% mem=64.00% valid=1/1` on the board. Existing partition and configuration data were retained.

## 2026-08-26 — Router load and extended telemetry

### 中文

- 第 6 页由 ESP32 本机调试信息改为路由负载：总连接数、TCP/UDP/ICMP、在线客户端、网关丢包与抖动。
- 网络健康页新增 60 点窗口丢包率、平均延迟和相邻有效样本抖动，并按证据区分丢包、高延迟和链路不稳。
- WAN 页合并 `iface_check` 与 `iface_stream`，显示分线路实时上下行、连接数、累计量和收发丢包；未配置的第二 WAN 显示 `UNUSED`，不再误报离线。
- 终端排行增加上传速率；路由健康页改为路由累计 RX/TX；无线页增加活跃、空闲和历史峰值终端数。
- 扩展数据仍每 3 秒只请求一类，同一数据源约 9 秒更新；可信窗口据此调整为 20 秒，并修复 AC 统计失败时旧数据被重新标记为实时的问题。
- 重绘第 7–10 页预览并同步完整十页 v2 总览；旧概念稿明确标记为 legacy，不再与当前固件页面合同混淆。
- 修复路由温度空数组被误当成 `0 C`：兼容数字/字符串数组；当前接口没有温度样本时明确显示 `NO DATA`，不以 ESP32 本机温度冒充路由器温度。
- 修复 Top Clients 因 JSON 字段顺序导致上下行恒为 0，并把 WAN、CPU/MEM、连接数、累计量、运行时间和版本字段改为独立有效性判定；字段缺失不再冒充真实零值。
- 全局 WAN 状态改由线路检查结果驱动，WAN 对象解析严格限制在各自 JSON 边界；AC 正常关闭使用灰色待机语义，背光在面板上电前即被主动拉低。

### English

- Replaced the ESP32 debug page with router load: total, TCP, UDP, and ICMP sessions, online clients, gateway loss, and jitter.
- Added 60-sample loss, average latency, and adjacent-valid-sample jitter evidence to Network Health, with distinct conclusions for loss, latency, and instability.
- Merged `iface_check` and `iface_stream` on the WAN page for per-line live rates, sessions, totals, and dropped packets; an unconfigured second WAN now reads `UNUSED` instead of false offline.
- Added upload rate to Top Clients, router cumulative RX/TX to Router Health, and active, idle, and peak client counts to Wireless AC.
- Kept one extended request every three seconds, yielding about nine seconds per source; adjusted freshness to 20 seconds and fixed stale AC statistics being relabeled live after a failed statistics response.
- Redrew the pages 7–10 preview and synchronized the complete ten-page v2 overview; the older concept sheet is explicitly marked legacy instead of posing as the firmware contract.
- Fixed an empty router-temperature array being misread as `0 C`: numeric and quoted arrays are accepted, while a missing sample now reads `NO DATA` rather than substituting the ESP32's own temperature.
- Fixed Top Clients rates being forced to zero by JSON key order, and added independent validity contracts for WAN, CPU/memory, session counts, totals, uptime, and version fields so missing data cannot masquerade as a real zero.
- Drove global WAN state from line-check results, bounded every WAN parse to its own JSON object, rendered an intentionally disabled AC as idle instead of failed, and asserted backlight-off before panel power-up.

### Validation boundary / 验证边界

PlatformIO completed with 90,948 bytes RAM and 1,173,661 bytes Flash. OpenOCD selected the Espressif USB-JTAG device with serial `AC:A7:04:F6:68:D4`, independently wrote and verified bootloader, partition table, and the Live application, then reset the board. The reset capture passed the 8 MB PSRAM test, recovered from expected pre-DHCP connection attempts to HTTP 200, and anonymously confirmed three client rows, AC-off state, and two WAN status/stream pairs. A following steady-state sample reached `curve_fps=15.0`, with 86,879 bytes internal RAM free and a 31,744-byte largest block; no panic, assert, abort, or reboot appeared. Direct observation is still required for clipping, semantic colors, and rapid page switching on pages 6–10. Router addresses, client names, and credentials are not logged.

## 2026-08-26 — Real-time trend clock and PSRAM headroom

### 中文

- 曲线弹簧保持固定 15 Hz 临界阻尼步长，横轴按真实经过时间累计；LVGL 回调偶发延迟时补齐列数，使 300px 全宽趋势仍对应约 20 秒。
- 将五个 CPU 绘制用 Canvas 历史缓冲区和 8KB HTTP 响应缓冲区显式迁移到 PSRAM；LCD i80 DMA 缓冲继续保留在内部 RAM。
- HEAP 页面和 30 秒日志改为报告真正稀缺的内部 RAM、最小值与最大连续块，不再让 8MB PSRAM 掩盖内部内存压力。
- JSON 轻量解析器的固定搜索窗口收口到响应字符串终点，截断或格式变化时不再构造越过 NUL 的窗口。

### English

- Kept the curve spring on a fixed 15 Hz critically damped step while accumulating real elapsed time for horizontal columns, preserving the approximately 20-second meaning of the 300 px trend under LVGL callback jitter.
- Moved five CPU-rendered canvas-history buffers and the 8 KB HTTP response buffer explicitly to PSRAM while keeping the LCD i80 DMA buffers in internal RAM.
- Changed the HEAP page and 30-second telemetry to report scarce internal RAM, its minimum, and largest contiguous block instead of hiding pressure behind the 8 MB PSRAM total.
- Clamped the lightweight JSON parser's fixed search windows to each response's terminating NUL so truncated or changed payloads cannot create out-of-string boundaries.

### Validation boundary / 验证边界

USB-JTAG flashed and independently verified the bootloader, partition table, and Live application, then reset the board. Runtime logs confirmed the 8 MB PSRAM test, the 8 KB response buffer in PSRAM, Wi-Fi/IP acquisition, a live iKuai HTTP 200 response, and a steady second-window `curve_fps=15.0`. Internal free RAM settled at 87,767 bytes with a 31,744-byte largest block; the 40-second steady-state capture showed no error, panic, assert, or reboot. Initial HTTP connection errors occurred before DHCP completed and recovered automatically. Direct observation is still required for startup artifacts, button feedback, rapid page switching, and any visible two-column catch-up stutter.

## 2026-08-23 — Rendering, trust state, and navigation hardening

### 中文

- 焦点吞吐主数字从 LVGL 默认 4bpp Montserrat 48 改为项目原生 2bpp 清晰数字字体，避免低像素密度屏上的灰边。
- 首帧 flush 增加 1 秒超时；成功后才开背光，超时时保持黑屏并继续等待迟到的完成回调，避免花屏和 UI 任务永久等待。
- 将 `WARMING/LIVE/STALE/TIMEOUT/OFFLINE/DEMO/NO DATA` 收敛为统一数据可信度模型；`STALE` 使用橙色提醒，不再冒充红色故障。
- 吞吐单位增加 768/1152 回切迟滞，降低阈值附近 `KB/s` 与 `MB/s` 反复切换。
- 将两个板载按键改为固定方向：BOOT/GPIO0 上一页、IO14/GPIO14 下一页；移除多击窗口与按压时长判断，30ms 消抖后立即响应，十页系统最多五步可达。
- 修复切页时上一页残留：移除旧页/新页同时平移的 190ms 动画，改为隐藏全部旧页、显示目标页并整屏失效，适配 LVGL partial buffer。

### English

- Replaced the focus throughput value's built-in 4bpp Montserrat 48 font with the project's native crisp 2bpp metric font.
- Added a one-second first-flush timeout. The backlight turns on only after a completed transfer; timeouts stay dark while waiting for a late completion instead of blocking forever.
- Centralized `WARMING/LIVE/STALE/TIMEOUT/OFFLINE/DEMO/NO DATA` as data-trust states; stale data now uses warning orange rather than fault red.
- Added 768/1152 unit hysteresis to prevent repeated `KB/s` and `MB/s` switching near thresholds.
- Assigned the two onboard buttons dedicated directions: BOOT/GPIO0 for previous and IO14/GPIO14 for next. Removing multi-click and hold timing makes navigation respond immediately after 30 ms debounce while keeping every page within five steps.
- Fixed previous-page ghosts during navigation by removing the 190 ms two-page translate animation and switching atomically to one visible page followed by a full-screen invalidation for the LVGL partial buffer.

### Validation boundary / 验证边界

The live-data build enabled `APP_REQUIRE_LIVE_MODE`, which would fail compilation if `APP_DEMO_MODE` were enabled. PlatformIO completed at 67.3% RAM and 37.0% Flash. USB-JTAG verified the bootloader, partition table, and application independently, then runtime logs confirmed 8 MB PSRAM, `LCD ready`, the UI task on core 1, Wi-Fi/IP acquisition, an iKuai HTTP 200 response, and a healthy 30-second heap/curve report. No first-flush timeout, panic, assert, or reboot appeared. Cold-boot flower-screen removal, font sharpness, and both physical button directions still require direct physical-screen observation.

## 2026-08-21 — Data trust and recovery UX / 数据可信度与恢复体验

### 中文

- 为 system、WAN、客户端排行和无线 AC 数据分别记录成功时间；超过 10 秒显示 `STALE`，不再把旧缓存伪装成实时数据。
- 兼容 iKuai 不同固件的速率单位：原始瞬时值作为兜底，只有累计计数差分关系合理时才换算，避免 1024 倍误差；客户端排行同步使用检测到的单位。
- 将 Ping 文案统一为 `GW`，明确显示的是本地网关延迟；网络健康页新增路由不可达、API 超时、Token/认证失败和 HTTP 错误提示。
- Wi‑Fi 断线改为指数退避重连（最长 30 秒），网络变化时重建网关 Ping 会话并清空旧速率基线。
- 单击/双击判定窗口从 350ms 缩短为 260ms，并短暂闪亮页码点确认按键；背光映射扩展到 0–100%，模板日间 45%、夜间 12%，主页显示 `NIGHT DIM`。
- 实机复核：成功烧录到 T-Display-S3，8MB PSRAM 测试通过，获取真实 Wi‑Fi 地址、启动网关 Ping、iKuai HTTPS 返回 200；随后监听 25 秒无重启、assert、panic 或 abort。

### English

- Added independent freshness timestamps for system, WAN, top clients, and wireless AC data; values become `STALE` after 10 seconds instead of looking live when cached.
- Added iKuai rate-unit protection: raw instantaneous fields remain the fallback and counter-derived rates are accepted only when their unit relationship is plausible, preventing a silent 1024x error. Client ranking uses the detected scale too.
- Renamed ping labels to `GW` to identify local-gateway latency; the network-health page now distinguishes unreachable router, API timeout, token/auth failure, and HTTP error.
- Wi-Fi recovery now uses exponential backoff up to 30 seconds; a network change recreates the gateway-ping session and resets old rate baselines.
- Reduced the single/double-click decision window from 350ms to 260ms and briefly flashes the active page dot as feedback. Backlight mapping now accepts 0–100%; the template uses 45% day and 12% night levels, with `NIGHT DIM` shown on the home footer.
- Physical recheck: flashed to T-Display-S3, passed the 8 MB PSRAM test, obtained a real Wi-Fi address, started gateway ping, and received HTTP 200 from the live iKuai API; a further 25-second monitor showed no reboot, assert, panic, or abort.

### Validation boundary / 验证边界

The serial run confirms boot, networking, API consumption, and runtime stability. Final judgment of font sharpness, brightness, and every page transition still requires direct observation of the physical display.

## 2026-08-21 — UI layout and physical-link validation

### 中文

- 修复 CPU/MEM 数值变化时 `%` 单位位置不随文本宽度更新的问题，避免单位漂移和重叠。
- 保留速率单位的动态宽度对齐，统一小屏上的数字、单位和胶囊标签基线。
- 更新中英文根 README 与固件 README：明确十页固件结构、UI SVG 预览、背光默认值和 15 FPS 曲线行为。
- 新增本次实机验证记录：固件成功编译并烧录到 T-Display-S3，8MB PSRAM 测试通过，Wi‑Fi 关联成功，真实 iKuai HTTPS API 返回成功，监控期间未观察到重启。
- 私有 Wi‑Fi、iKuai token、证书、串口路径和本地生成配置继续保持在 Git 之外。

### English

- Fixed CPU/MEM `%` suffix placement when the value width changes, preventing drift and overlap.
- Kept width-aware alignment for rate units so values, units, and capsule labels share a stable small-screen baseline.
- Updated the bilingual root README and firmware README with the ten-page structure, UI SVG previews, backlight defaults, and current 15 FPS curve behavior.
- Added physical validation evidence: the firmware built and flashed to a T-Display-S3, the 8 MB PSRAM test passed, Wi‑Fi associated, the live iKuai HTTPS API returned successfully, and no reboot was observed during the monitored run.
- Private Wi‑Fi settings, iKuai tokens, certificates, serial paths, and generated local configuration remain outside Git.

### Validation boundary / 验证边界

Build, serial, and API evidence confirm the firmware is running on the target board and can consume live telemetry. Final visual acceptance of every page—including display-angle readability and all transition states—still requires direct observation of the physical screen.
