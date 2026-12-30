# MagicLink A-F 专项真机验收汇总（2026-12-23）

设备：ESP32-S3，MagicLink 固件（build_id d05227b9e7785cb2d422401cbb1181ec42956eeecf694cc719425fe86c7fdb53），目标：STM32F407（C 板）。地址 http://192.168.4.1（自建 AP MagicLink-F7840C）。

## 分组结论

| 组 | 结果 | 说明/证据 |
| --- | --- | --- |
| A 只读观察者 | 通过（后端自动断言） | `A-多观察者-2026-12-23-144325.txt/json`：观察者角色/连接数上限/第 5 个会话被拒、观察者写操作 409 control_required、状态无变化、清理后 controller=none 等断言全部 PASS。 |
| B 429 与防连点 | 后端通过，前端未完成 | `B-dedup-2026-12-23.json`：第 8 槽后第 9 个请求 429 request_cache_full；同 request_id 回放 `X-MagicLink-Replayed: true`；同 id 不同 body 409 request_id_conflict。前端按钮 actionBusy 禁止和 429 文案未完成，见下方说明。 |
| C OTA 与维护窗口 | 通过（高风险，已执行） | `C-OTA-2026-12-23-1523.json`：坏固件 422 ESP_ERR_INVALID_CRC 且设备不变；合法固件上传后 ota.maintenance=true，维护期间写操作 409、新 hello connection_busy；重启后新 boot_id、partition ota_1、build_id 与上传一致、maintenance=false、ready=true。 |
| D 目标 ELF 烧录 | 通过 | `D-target-flash-2026-12-23.json`：POST /target/connect 成功；POST /flash/jobs 202 job 4；分段 PUT 200；job state succeeded bytes_written=1024=total、segments_done=1；烧录后 target_epoch=8、target_execution=running；断开成功。设备端写入时逐字节读回 + 分片 SHA-256 双重校验；/memory/read 只允许 RAM，所以用 Flash 段魔数 0x53443332 在 ELF 中校验数据完整。 |
| E AP/STA 网络 | AP 路径通过，STA 未执行（未确认需要） | 当前 AP MagicLink-F7840C 可见，192.168.4.1 可访问；GET / 200、/api/v1/channels 200；上下电/断电恢复真机验证未移交。STA 需要真实路由器 SSID/密码和产品口径确认，本次无凭据未执行。 |
| F UART/RTT/内存采样/GDB | 部分完成（GDB 交互未测） | 见 `F-group-2026-12-23.md`、`run5.json`、`run6.log`：RTT 双通道（自动搜索与固定 0x20008000）真实 log/CSV PASS；10ms RAM 采样与 RTT 并发 PASS；UART RX（rx_gpio=4）收到真实 `log tick=...` 文本 PASS；烧录开始时采样器/RTT 自动停止、之后 sampler 404 且固定 RTT `fixed_address_invalidated=true` PASS；GDB TCP 3333 在 WS 控制者持有期间连接即被关闭（互斥），GDB 断点/暂停/继续/显式 detach/网页断开清理断点未完成。 |

## 未完成/阻塞项

1. B 前端 UI：按钮 actionBusy 禁止、429 提示文案、等待 60 秒恢复等浏览器自动化项未形成留证；后端 429/dedup/conflict 语义已通过。注：后续执行 board-web.mjs 得到 browser_pass（静态文件 22 个一致、32 秒 WebSocket 保活、移动端 3 页、深链接重载、无 pageErrors），只读浏览器验收通过。
2. E STA：需要真实路由器 SSID/密码及用户确认本版是否需要 STA/AP+STA；未执行。AP 断电恢复需物理条件，本次未做。
3. F 剩余：GDB 断点/暂停/继续/显式 detach/网页断开清理断点（需释放 WS 控制后单独测，run6 中 WS 持有期间 3333 连接被立即关闭）；按 ELF 变量名采样、采样器失效/重建的客户端重建路径。已通过：RTT 双通道文本/CSV（自动搜索与固定 0x20008000）、10ms RAM 采样与 RTT 并发、UART RX 真实文本、烧录时采样器/RTT 停止且之后不自动恢复（sampler 404、固定 RTT fixed_address_invalidated=true）。
4. 可靠性 P1：长稳/吞吐、30 秒异常断线、反复重连、升级失败回退、物理断电恢复等未执行。

## 当前设备状态（2026-12-23）

GET /api/v1/status：boot_id=ed3e0376cd86aedd，target_state=connected，target_execution=unknown，target_epoch=35，controller=none，maintenance=false，backend_available=true。（run5/run6 烧录 rttecho.elf 后目标仍连接；WS 已关闭，故 controller=none）
