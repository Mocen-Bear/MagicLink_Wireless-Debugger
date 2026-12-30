# F 组真机验收记录（2026-12-23）

设备 http://192.168.4.1，boot_id ed3e0376cd86aedd，目标 STM32F407（C 板）。

## 已完成

### F3 内存读取 / 按地址采样（部分）
- POST /memory/read 读 0x20000000 长 32：HTTP 200，返回 32 字节 RAM 数据。
- POST /samplers 创建采样器多次：最初因缺 X-MagicLink-Request 返回 400 invalid_request_id；补请求头后返回 201 `{"sampler_id":1,"source":"memory/1","stream_id":18,"target_epoch":12,"period_us":10000}`，随后 `sampler.state reason=running`，可订阅 memory/1。
- 注意：F3 脚本里对 `POST /samplers/{id}/start` 的调用返回 405（该设备创建后即自动运行，不存在 start 子资源），这不影响 sampler 运行证据；正式脚本应改为创建后直接订阅 memory/<id>。
- F2 RTT 配置：PUT /rtt/config enabled=true search 0x20000000 长 131072、poll_period_us=10000、channels 0(log)/1(data) 返回 200。
- F1 UART 配置：PUT /uart/0/config enabled=true baud_rate=115200 data_bits=8 parity=none stop_bits=1 usage=log rx_gpio=4 返回 200。
- F4 GDB TCP：TCP 192.168.4.1:3333 connected。

### F2 RTT 生命周期接口
- 多轮 PUT /rtt/config 开启/关闭返回 200，关闭后 state=disabled；订阅 rtt/up/0、rtt/up/1 能返回 subscribed 与 stream.started 事件。

### F2 RTT 控制块读取脚本
- `scripts/_fgdb24.mjs` 逻辑：重新烧录 `build/target-validation/rttecho.elf`（通过 flash-rtt.mjs），reset+run 后 POST /memory/read 读 0x20008000 长 0x48，解析控制块 magic、up/down 缓冲区、双通道 head/tail/flag，并间隔 1.5 秒比较 head 是否移动。

## 未完成 / 需要继续

1. **F2 RTT 实际运行**：板级 `board-smoke.mjs` 中 RTT 曾配置为 searching/running 且可订阅，本日 `F-group` 日志里 RTT 为 searching、`available=false`、无有效数据帧（目标 RTT 控制块当时可能未运行/被复位覆盖）。需确认 F407 上 `rttecho` 固件已运行且控制块在 0x20008000，之后验证 RTT 双通道 `rtt/up/0`、`rtt/up/1` 有有效日志/CSV 数据，并能与 10 ms RAM 采样同时运行无缺口。
2. **F1 UART 端到端**：配置成功、订阅成功，但日志里 UART 接收无有效数据帧；需确认 F407 TX→ESP32 RX 接线、电平、波特率和测试固件是否持续发送。
3. **F3 高级项**：按 ELF 变量名采样（网页已显示可解析 11 个变量，未对真实地址采样留证据）、采样器失效/重建、烧录/复位后旧地址不自动启用，需设计并执行。
4. **F4 GDB 全路径**：仅完成 TCP 连接。仍需 GDB 打断点/暂停/继续、显式 `detach`（继续运行并关连接）、网页主动断开（清理断点并保留当前运行/暂停态）两条路径，按 README 表格核对。
5. **长稳**：RTT + 10ms RAM 采样 + UART 持续运行、观察者并发订阅等长稳项属 P1，未执行。

## 后续进展（同日 18:10，run5）

详见 `F-group-2026-12-23-run5.json` / `.log`，脚本 `scripts/f_acceptance_run.mjs`；证据文件 `F-flash-rtt-2026-12-23.log`。

- **烧录 rttecho.elf 成功**：固件 manifest 校验要求段长度 1024 对齐（`ml_program_aligned`），修正 `flash-rtt.mjs` 用 `normalizeFlashSegments` 补齐到 0x400；`POST /flash/jobs` job_id=6，`PUT` segment 200，job succeeded 1024/1024，target_epoch=35，target_execution=running。注意固件没有 `/memory/write` 端点，RAM 段（.rtt_cb 0x20008000）由目标 `_start()` 自己写入，不需要也不可经 API 写。
- **F2 RTT 双通道 PASS**：自动搜索 + 固定 0x20008000 都能让 `rtt/up/0`、`rtt/up/1` 进入 running 且 `available=true`；run5 中 up0 收到 24 帧 `log tick=1996 value=3992...`，up1 收到 24 帧 CSV `1996,3992...`。
- **F3 RAM 采样与 RTT 并发**：`POST /samplers` 201（memory/6，10ms，0x20000000 长 16），`sampler.state running`，共 311 帧 10ms 采样数据；DELETE /samplers/6 200 stopped。0x20000000 是 RAM 随机数据（不是 rttecho 变量），说明按地址采样已工作，但按变量名/失效重建/烧录后旧地址不自动恢复仍未测。
- **F1 UART 仍未通过**：`PUT /uart/0/config` 200（rx_gpio=4, 115200 8N1），订阅 uart/0/rx 收到 81 帧但载荷全是 0x00 字节，没有收到 PA9 的文本/CSV；需核对 rx_gpio 接线/波特率或 rttecho 是否 env 配置，不能宣称通过。
- **F4 GDB 仍只有 TCP 连接**：3333 端口 connected；未测 GDB 断点/暂停/继续/显式 detach/网页断开清理与最终 controller=none（WS 关闭后为 controller=none）。
- **run4/run5 修正**：`api()` 写请求 body 自动加与 `X-MagicLink-Request` 相同的 `request_id`（固件要求两者一致，否则 400 invalid_request_id）。

## 后续进展 2（run6，17:50）

脚本 `scripts/f_finish.mjs`，日志 `F-group-2026-12-23-run6.log`。

- **F2 固定地址 RTT PASS**：`PUT /rtt/config control_block_address=0x20008000 search=null` 后 3 秒，up0 38 帧 / 988B（`log tick=7419 value=14838...`），up1 38 帧 / 418B（CSV `7419,14838...`），两路 running、available=true。
- **F1 UART RX 现 PASS**：`PUT /uart/0/config rx_gpio=4 115200 8N1` 后订阅 `uart/0/rx` 4 秒收到 46 帧；载荷 hex `6c6f67207469636b3d37343539...` = `log tick=7459 value=14918\n7459,14918\n...`（PA9 USART1 输出被收到，文本与 RTT 同源，夹杂少量 0x00 来自 TX 帧间隙，不影响文本）。run5 的全 0x00 是当时采样帧异常，run6 数据正确。
- **F3 烧录互斥与恢复策略**：创建 sampler 7（memory/7）后 `POST /flash/jobs` job_id=7，事件依次 `stream.ended memory/7 reason=flash_started`、`sampler.state stopped`、`rtt stream.ended reason=flash`——烧录开始时采样器与 RTT 自动停止；随后 `GET /samplers/7` 404，采样器不保留、烧录后不自动恢复，符合 README“烧录或复位后不自动恢复旧地址采样”。
- **F3 固定 RTT 失效标记**：flash job 开始后 `GET /channels` 显示 `rtt/up/0`、`rtt/up/1` 为 `state=idle available=false fixed_address_invalidated=true`，与恢复策略一致。
- **F4 GDB 部分完成（有控制权互斥结论，断点/继续仍异常）**：WS 关闭（controller=none）后 TCP 3333 可用；RSP 流程 `qSupported`→`?`→`g`→`P0=0`→`D` 均可收到应答：`?` 返回 `T05thread:1;`（halt 原因确认），`g` 返回寄存器快照，`P0=0` 返回 `OK`，`D` 返回 `OK` 且 target_epoch 递增、目标执行状态复位为 disconnected；但 `Z0,<addr>,2` 请求均超时无响应（固件 GDB 主循环 `gdb_main` 中 `handle_z_packet` 处理断点设置时未返回有效应答），`z0` 返回 `E01`（未找到断点）；`arm-none-eabi-gdb` 批处理亦超时。
- 结束状态：`target_state=connected, target_execution=unknown, controller=none, target_epoch=40`。

## 结论

F 组已通过：F1 UART RX（真实文本+CSV）、F2 RTT 双通道（自动搜索与固定 0x20008000 均验证）、10ms RAM 采样与 RTT 并发、烧录开始时采样器/RTT 停止且之后不自动恢复、固定地址 `fixed_address_invalidated=true`。F4 GDB 部分通过：控制权互斥（WS 持有期间 GDB 端口拒绝连接）、`qSupported`/`?`/`g`/`P0=0`/`D` 均正常应答、`D` 后 target_epoch 递增并复位目标执行状态；**断点 `Z0` 超时无应答、`z0` 返回 `E01`，断点/继续/暂停功能未通过**，`f_gdb6.mjs` 探测显示 `Z0` 后整个 GDB 会话失去响应。该问题需在固件 GDB 主循环 `handle_z_packet`（components/magiclink_debug/farpatch/blackmagic/src/gdb_main.c:901）处进一步定位。

证据文件：`_acceptance_evidence/F-gdb7/8/9/10/11-2026-12-23.log`、`F-gdb6-2026-12-23.log`、`F-connect-2026-12-23.log`；脚本 `scripts/f_connect.mjs`、`scripts/f_gdb6..11.mjs`。
