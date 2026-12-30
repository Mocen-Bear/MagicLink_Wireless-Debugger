# MagicLink 网页 OTA

实现：ESP-IDF `app_update`，本地浏览器上传应用 BIN，双槽升级及启动确认。网页资源与固件一起更新/回滚。无云服务、断点续传、固件签名或额外身份认证；沿用现有可信局域网和独占连接边界，SHA-256 只验证传输完整性。

## 使用

1. 打开设备网页，建立 **控制** 连接。已有 GDB 会话或 STM32 烧录任务须先结束。
2. 在“MagicLink 固件更新”中选择本板配置构建出的 `magiclink.bin`，点击“上传并更新”。不要上传 STM32 ELF、bootloader、分区表或 merged flash 镜像。
3. 网页依次显示“传输中”“校验中”；设备校验并重启后，浏览器核对新 boot ID、目标构建指纹和启动确认。确认成功显示“完成”，倒计时 5 秒自动刷新页面；回滚、超时或上传失败不触发倒计时。
4. 重启后重新建立独占连接。若 STA 地址改变，连接设备 AP 找回网页。响应丢失时刷新固件状态确认结果，不自动重复上传。

可更新同版本或降级，不启用 eFuse 防降级。镜像必须为 ESP32-S3 且项目名与当前应用匹配；同一项目的不同 GPIO 配置不会自动区分，必须选择对应板卡镜像。

## 分区和首次 USB 迁移

| 分区 | 起始地址 | 大小 |
| --- | --- | --- |
| nvs | 0x9000 | 0x6000 |
| phy_init | 0xF000 | 0x1000 |
| ota_0 | 0x10000 | 4 MiB |
| ota_1 | 0x410000 | 4 MiB |
| otadata | 0x810000 | 0x2000 |

原 factory 固件没有 OTA 接口，首次必须通过 USB 写入新 bootloader、分区表、应用和 `ota_data_initial.bin`。使用同一次构建生成的 `flash_args` / `idf.py flash`，其地址由构建系统生成；**不要执行 erase-flash**。NVS 地址和大小未变，常规写入不覆盖网络配置。迁移开始前保存现有镜像和配置；首次分区迁移中断仍需 USB 恢复，不受应用 A/B 机制保护。

在已激活的 ESP-IDF 6.1 终端中，为已确认 GPIO12/11 板卡创建独立配置（以下仅构建）：

```powershell
npm.cmd --prefix web run build
idf.py -B build-ota-board -D SDKCONFIG=build-ota-board/sdkconfig -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;boards/esp32s3-devkitc-gpio.defaults" build
```

已有构建目录时继续使用该目录原来的 SDKCONFIG 路径，不能在同一构建目录中随意切换配置来源。仓库默认配置未启用 BMP，调试板应使用上述板卡 defaults。部署时在正确串口上使用相同构建目录和配置执行 `flash`；之后网页 OTA 只上传该目录的 `magiclink.bin`。常规 OTA 不修改分区表、bootloader 或 NVS。

`CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y` 为必需项。旧 sdkconfig 不会自动采用 defaults 中的新值，需显式启用；组件在缺失该配置时拒绝编译。

## 更新事务与调试互斥

- HTTP POST 接收使用 CPU0 独立 worker，4 KiB 内部 RAM 缓冲；HTTP 主任务继续处理心跳、状态和网页。
- 创建更新必须持有 WebSocket 独占权。维护状态与控制者/Flash exclusive 锁使用同一临界区，拒绝 GDB 占用、目标烧录占用及第二个 OTA。
- BMP 执行器在提交任务前计数，维护期间拒绝新任务；OTA 在开始写 Flash 前等待已接收的目标操作全部结束，最长 5 秒。阻塞时更新失败，不强行停止目标操作。
- 服务层暂停 RTT、内存采样；拒绝控制者的 HTTP 修改/内存读请求以及新独占连接。维护标志不会因控制 WebSocket 断开而提前释放。UART 接收可能继续，但不保证升级期间实时性或无丢帧。
- 目标不会因升级被主动继续、暂停或复位。成功后设备重启，观测配置须重新建立；失败则释放维护门控。
- 首块累计到完整镜像/应用描述头后检查 magic 和项目名；芯片兼容及完整 ESP 镜像校验由 IDF 处理。整文件 SHA-256、长度、`esp_ota_end()` 全部通过后才调用 `esp_ota_set_boot_partition()`。
- 网络无数据等待上限 30 秒，总上传上限 5 分钟。失去独占权、断线、写入失败、摘要错误均放弃本次更新。切换成功后的响应即使丢失仍按计划重启。

## 启动确认与回滚

`app_main()` 开始时检测 `PENDING_VERIFY`，启动 30 秒定时重启保护。NVS、网络、调试初始化、服务创建、静态网页路由注册、OTA 路由注册均必须成功。

服务就绪 5 秒后，由独立任务请求本机回环地址的 `/` 和 `/api/v1/status`，两者必须返回 HTTP 200 和非空内容，才调用 `esp_ota_mark_app_valid_cancel_rollback()`。不要求 STA 连接路由器或 STM32 在线。

待确认镜像探测失败时标记无效并重启；初始化崩溃或未确认前重启由 bootloader 回退。30 秒保护依赖调度器和 esp_timer 能运行，不能替代硬件看门狗。确认后的业务缺陷不会自动回滚；这是启动可用性检查，不是完整功能验收。应保持 NVS 格式向后兼容。

## HTTP API

`GET /api/v1/ota`：公开读取 `state`、`received`、`total`、`error`、`boot_id`、`version`、`build_id`（ELF SHA-256）、`partition`、`capacity`、`pending_verify`、`ready`、`maintenance`。传输用 SHA-256 与 ELF 构建指纹含义不同。

`POST /api/v1/ota`：原始 BIN 请求体，要求已知 Content-Length、`Content-Type: application/octet-stream`、`X-MagicLink-Connection`（16 位十六进制独占连接 ID）、`X-MagicLink-SHA256`（64 位十六进制整文件摘要）。不使用 JSON mutation 去重包装，失败后重新上传前应查询状态。

成功：HTTP 200，`{"state":"rebooting","build_id":"..."}`，约一秒后重启。成功只表示镜像已提交，须重连确认启动结果。非法请求 400、占用/未通过启动检查 409、长度异常 413、更新校验或传输失败 422、资源不足 503。维护期间 `/api/v1/status` 也显示 `maintenance`，`/api/v1/capabilities` 公布 `ota_available`。

## 验证

主机检查：

```powershell
npm.cmd --prefix web run check
npm.cmd --prefix web test
python components/magiclink_ota/tests/worker_test.py
python components/magiclink_ota/tests/maintenance_test.py
python components/magiclink_ota/tests/boot_test.py
```

worker 测试使用生产函数和故障注入的 HTTP/Flash 适配器，覆盖碎片化接收、成功写入、断线、摘要不符、写入/结束/切换失败、错误镜像/项目、独占权丢失、超时、分配失败和未完成头部。维护测试编译实际独占权源码；启动测试覆盖确认成功、网页/状态探测失败及确认 API 失败。它们不模拟真实 Flash 掉电或 bootloader 启动。

已完成 USB 迁移、STA 下正常接口 OTA、受控自检失败回滚、GDB 占用拒绝、升级期间控制互斥及网络配置保留验证，见 [上板记录](ota-board-validation-2026-11-15.md)。网页按钮端到端验收按用户要求暂缓；AP 路径、物理断电、上传中断和 STM32 烧录期间并发测试仍待验证。
