# 2026-12-16 API 事件与脚本端到端验证

硬件与软件：

- MagicLink：ESP32-S3，经 CH343 USB 串口 `COM7`（`USB\VID_1A86&PID_55D3`）连接并烧录。
- 设备地址：`http://192.168.4.1`，AP `MagicLink-F7840C`。
- 固件 `build_id`：`62af6dc15b5198d789f2493caef4fbdc1241e3072af133ec32335aecc9610add`（含下方第 5 项 `OP_RUNNING` 修复后重新构建并烧录），运行分区 `ota_0`。
- 目标：STM32F407IGH 开发板 C（C 板），SWD 连接，运行自建 `rttecho` 测试固件：RTT 控制块固定在 `0x20008000`（ch0 文本日志、ch1 CSV `counter,counter*2`，各 256 字节），计数器位于 `0x2000F000`。

## 已通过

- 网页 `npx svelte-check --threshold error` 0 错误 0 警告；`npm test` 9 个测试文件 22 项通过；`npm run build` 成功生成内嵌资源（`svelteesp32.h` 约 404 kB）。
- `idf.py build` 成功；`idf.py -p COM7 -b 460800 flash` 写入并校验通过（`Hash of data verified`）。
- 新增 WebSocket 事件在真实设备上可观测：
  - `job.progress`：烧录任务 `queued` → `running` → `succeeded` 三帧，`bytes_written`/`bytes_total`/`segments_done` 正确。
  - `target.state`：目标连接、烧录后复位等状态变化时广播，含 `target_epoch` 与 `controller`。
  - `control.changed`：每次 `hello` 成功后广播 `acquired`，携带 `connection_id`；控制连接关闭后可由新连接重新获取。
- `scripts/api-flash.mjs` 流式烧录 `rttecho.elf`：1 个 1024 字节对齐段、共 2048 字节，PASS，目标复位运行，`target_epoch` 从 1 变为 2。
- RTT 自动搜索：在 `0x20000000 + 131072` 范围绑定成功，双通道 `running`。2.5 秒内收到 190 帧，其中 ch0 `log tick=… value=…` 166 行、ch1 两列 CSV 166 行，数值递增。
- RTT 固定控制块 `0x20008000`：绑定成功，1.5 秒内收到 116 个文本帧。
- 内存采样器：在 `0x2000F000` 读取 4 字节 `u32`，10 ms 周期，1.5 秒收到 152 个样本，从 `1318226116` 递增到 `1318226215`；`GET /samplers/{id}` 返回 `running` 与范围，`DELETE` 返回 `stopped`。
- 目标控制：`POST /target/halt` 与 `/target/resume` 均返回 `succeeded`，重启 RTT 配置后观察状态。
- `scripts/api-stream.mjs` 三种模式实测：
  - `rtt/up/0 --rtt-search … --log` 打印 `log tick=… value=…`；
  - `rtt/up/1 --rtt-search … --columns 2 --format csv` 打印 `[data] counter,counter*2`；
  - `memory --address 0x2000F000 --type u32` 打印持续递增的 `u32`。
- 控制释放后关闭 WebSocket，再建立新连接重新取得控制权成功（`control released and reacquired`）。

## 修复

1. 新增 `job.progress`、`target.state`、`control.changed` 事件及广播函数，分别接在烧录创建/进度/结束/失败、目标动作、`hello`/会话释放处。
2. `docs/api.md` 按实际实现记录端点、事件、40 字节二进制帧（偏移 16 为 u64 设备时间戳、24 为 u64 流内位置）及内存采样载荷格式。
3. `scripts/api-stream.mjs` 改为自带最小解析器，避免 Node 无法直接导入含 TypeScript 参数属性的 `web/src/streams.ts`；新增 `--rtt-search` / `--rtt-fixed`，并修正内存采样载荷（`u32 count` + 每范围 28 字节头）的解析。
4. `scripts/api-flash.mjs` 增加 `--verbose` 事件统计，便于核对新事件。
5. `components/magiclink_debug/farpatch_adapter.c` 的 `invoke_local()` 补上 `OP_RUNNING`：调用 `target_halt_poll(cur_target, &watch)`，`*(bool *)data = (state == TARGET_HALT_RUNNING)`，`TARGET_HALT_ERROR` 时返回 `ESP_FAIL`。此前该操作落入 `!cur_target->flash_mode` 分支返回 `ESP_ERR_INVALID_STATE`，RTT 任务在目标复位或 `target_epoch` 变化后置位的 `wait_running` 永远等不到“目标运行中”的确认，RTT 永久停在 `state:"searching"`。

## 修复后复测

- 复位后重新连接目标：`POST /target/connect` 返回 `succeeded`，`target_state` 为 `connected`，`target_epoch=1`。
- RTT 固定控制块 `0x20008000`：`/rtt/config` 后立即绑定，双通道 `available:true, state:"running"`，0.6 秒内 47 帧。
- RTT 自动搜索 `0x20000000:131072`：约 1.2 秒内绑定，双通道 `running`。
- RTT 与内存采样器共存（先绑定 RTT，再创建 10 ms 采样器，持续 20 秒），固定地址与自动搜索两种模式均 PASS：
  - 固定地址：`memory/1` 2007 帧单调递增（`1318775507` → `1318776838`），`rtt/up/0` 825 帧（1332 行日志）、`rtt/up/1` 817 帧（1332 行 CSV）。
  - 自动搜索：`memory/2` 2007 帧单调递增（`1318777053` → `1318778386`），`rtt/up/0` 722 帧（1334 行日志）、`rtt/up/1` 704 帧（1334 行 CSV）。
  - 结束后停止采样器与 RTT，目标保持 `connected`、`target_epoch` 不变、`maintenance:false`。
- 120 秒稳定性：内存采样器 11989 帧单调递增，`seq_gaps=0`，`gap events=0`，`target_epoch` 不变，`maintenance:false`。

## 限制与待验证

- UART 端到端（F407 TX → ESP32 RX）未验证，需物理接线。
- STA 联网未验证，缺真实 SSID / 密码。
- 长时间联合稳定性仅做了 120 秒采样与 20 秒共存验证；更长时间的 RTT + 采样并存、1 kHz 吞吐及断网恢复未验证。
- 幂等去重窗口为每连接 8 槽位 / 60 秒；短时间大量不同请求会返回 `429 request_cache_full`，脚本通过分阶段重连规避，行为已记录在 `docs/api.md`。
- 网页图形界面的完整交互验收未在本固件上重跑；本轮只覆盖类型检查、单元测试与构建。
- 当前 C 板 Flash 中为本次验证烧入的 `rttecho` 测试固件，不是用户业务固件。

## 复现

```powershell
# 订阅 RTT 日志 / CSV、内存采样
node scripts/api-stream.mjs http://192.168.4.1 rtt/up/0 --rtt-search 0x20000000:131072 --log --seconds 5
node scripts/api-stream.mjs http://192.168.4.1 rtt/up/1 --rtt-search 0x20000000:131072 --columns 2 --format csv
node scripts/api-stream.mjs http://192.168.4.1 memory --address 0x2000F000 --period 10000 --type u32 --seconds 5

# 流式烧录 ELF 并校验
node scripts/api-flash.mjs http://192.168.4.1 path/to/firmware.elf --verbose
```

需要电脑接入可访问 `192.168.4.1` 的网络（可连设备 AP）。每个脚本独占控制权，运行期间会顶掉浏览器连接。
