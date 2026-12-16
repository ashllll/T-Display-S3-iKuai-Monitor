# T-Display-S3 本地模型监控

适用于 LILYGO T-Display-S3 的 ST7789 并口屏，横屏 320×170，16 MB Flash 和 8 MB OPI PSRAM。固件只读取 Basalt 的 `GET /metrics`，不调用推理接口。默认每秒采样一次，检测到预填充或生成后每 500 毫秒采样一次。模型名来自 `engine.model`。服务端须提供 Basalt JSON 指标，只有 OpenAI 兼容的 `/v1` 接口无法提供这些数据。

## 屏幕

沿用 Basalt 控制台配色。空闲时使用灰白色，预填充和生成时状态与折线变橙，速度数字按当前速率和历史峰值从深橙过渡到暖白。服务未提供预填充峰值时，从最近请求中选取至少读取 512 个未缓存 token 的最高速度作为参考。加载用黄色，完成提示用橄榄绿，错误用红色。

| 状态 | 左侧大数字 | 右侧计数与折线 |
| --- | --- | --- |
| PREFILL | 提示词预填充速度，单位 tok/s | 输入 token 数和预填充速度趋势 |
| GENERATING | 当前解码速度，单位 tok/s | 已生成 token 数和解码速度趋势 |
| IDLE | 最近一次有解码速度的已结束请求，标记 LAST DECODE | 同一请求的输出 token 数和解码速度趋势 |
| LOADING | 服务报告的加载百分比 | 暂停显示生成指标 |
| ASLEEP、UNLOADED | 模型休眠或已卸载 | 暂停显示生成指标 |

速度标题旁的彩色时间在预填充和生成时显示当前请求已用时间（`live.elapsed_s`），空闲时显示与 LAST DECODE 同一条记录的总耗时（`duration_s`）。服务未提供耗时时隐藏该项。

空闲采样发现 `totals.requests` 比上一次增加时，状态栏短暂显示绿色 `IDLE +N`。即使短请求在两次采样之间完成，也能看到新增数量。初次连接、重连、累计值缺失或归零时不会提示。短请求的中间状态可能无法采到。

折线使用服务端最近 60 个采样点，约一分钟，纵轴按峰值缩放。底栏从左到右依次为占用槽位数/总数、排队请求数、第一张 GPU 的利用率、显存使用率和摄氏温度。缺失值显示 `--`。无有效更新超过 4 秒会清空实时读数。

开机光束持续 600 毫秒。状态变化时标签从右侧弹入。等长数字从右向左逐位上滚，每位 320 毫秒，相邻变化位错开 30 毫秒。数值未变时不重播，动画结束后停止连续刷屏。

## 配置和构建

在本目录运行命令。安装 PlatformIO Core，工程锁定 Espressif32 6.13.0、ESP-IDF 5.5.3 和 LVGL 9.2.2。板级文件 `src/lcd_driver.*`、`src/lv_port_disp.*` 和分区表 `partitions.csv` 已在本工程内，仓库的 `boards` 目录提供板型定义。

1. 首次配置用 `cp -n src/monitor_config.example.h src/monitor_config.h`，在本机填写 2.4 GHz Wi-Fi 名称、密码、Basalt 服务根地址和 API Key。地址包含协议和端口，末尾不带斜杠或 `/v1`。从 Basalt 服务管理者处取得密钥，只填密钥本身。未配置时显示 SETUP。
2. `pio run` 编译。首次构建会自动安装 PlatformIO 平台、ESP-IDF 和 Python 依赖，被中断后重跑即可续装；若 PyPI 下载慢或停摆，可在 `~/.config/pip/pip.conf` 配置国内镜像（如腾讯云 `https://mirrors.cloud.tencent.com/pypi/simple/`）。私有头文件、编译目录和 `backups/` 中的芯片备份只保留在本机。当前使用局域网 HTTP，凭据和数据以明文传输，仅适用于可信网络。不要分发实机固件。
3. 确认板型和串口后用 `pio run -t upload --upload-port PORT` 写入，用 `pio device monitor -p PORT -b 115200` 查看 USB 串口。将 PORT 换成开发板对应端口。写入会替换已有固件。

串口出现 `QWEN LCD_READY` 表示 LCD 完成首次传输。状态改变、检测到请求完成和每 10 次有效采样时打印状态码、成功计数与字段可用性。状态码 2、3、4 分别对应空闲、预填充和生成。`time_ok=1` 表示本次采样有耗时，`completed=1` 表示触发了新的完成提示。

若出现 NO WI-FI，检查 Wi-Fi 配置。OFFLINE 时检查开发板所在的无线网络能否访问模型服务端口，优先使用与模型主机同网段的 2.4 GHz Wi-Fi。AUTH ERROR 表示鉴权失败，10 秒后重试。DATA ERROR 时检查响应结构和 96 KiB 大小限制。

## 主机验证

先完成一次固件构建以安装依赖。将 `IDF_PATH` 设为 ESP-IDF 5.5.3 路径，例如本仓库的 `examples/qwen_monitor/.pio/core/packages/framework-espidf` 或本机 PlatformIO 的对应路径。

```sh
cmake -S tests -B .pio/native -DIDF_PATH="$IDF_PATH" -DCMAKE_POLICY_VERSION_MINIMUM=3.5
cmake --build .pio/native --parallel
ctest --test-dir .pio/native --output-on-failure
```

运行 `.pio/native/screen_test .pio/preview.rgb565` 可导出模拟数据的 320×170 RGB565 小端帧序列，帧率 25 fps。
