# OTA 上板验证（2026-11-15）

## 结果

已通过 USB 从原 factory 布局迁移，并在 STA 网络通过网页使用的 WebSocket + HTTP OTA 接口完成正常升级和启动失败回滚。网页已打开并确认固件更新入口存在；用户随后要求先完成接口和回滚验证，未执行浏览器选择文件及点击上传的端到端验收。AP 上传和物理断电测试本次未执行。

板卡：COM4，ESP32-S3，STA MAC 7C:4F:AD:2A:95:9C，16 MiB Flash。BMP 已启用，SWCLK GPIO12、SWDIO GPIO11。设备地址 http://192.168.2.139，AP 地址 192.168.4.1。

## USB 迁移与配置保留

- 读取完整 16 MiB 原 Flash，保存于 `build/ota-validation/pre-migration-full.bin`。备份包含 NVS 凭据，保持本地，不提交或分享。
- 核对原分区：NVS 0x9000/0x6000、PHY 0xF000/0x1000、factory 0x10000/4 MiB。
- 写入新 bootloader、分区表、ota_0 应用和 0x810000 的初始化 otadata；没有执行整片擦除，也没有写入 NVS 地址范围。
- 上板发现 HTTP 连接回收问题后，只通过 USB 更新 ota_0 应用一次；后续修复和测试使用 OTA。
- 初次重启后的整块 NVS 摘要发生变化。用 ESP-IDF NVS parser 比较后确认：变化仅涉及 `phy/cal_data` 校准记录，`magiclink_wifi` 命名空间中的配置记录保持一致。
- 所有升级及回滚结束后再次从 USB 读取 NVS，网络配置的两个存储记录仍与迁移前逐字节一致。设备无需重新配网即可连接原 STA，AP 名称也保持一致。

## 实际测试

| 场景 | 结果 |
| --- | --- |
| USB 迁移后启动 | ota_0，HTTP/WS/GDB 服务启动，ready=true |
| GDB 占有控制权时建立网页控制连接 | 拒绝：control_busy |
| GDB 占有控制权时 POST OTA | HTTP 409：debug_busy_or_control_required |
| 整文件 SHA-256 故意错误 | HTTP 422：ESP_ERR_INVALID_CRC；boot ID/分区不变，维护状态释放 |
| OTA 上传过程中请求目标 halt | HTTP 409，未执行暂停目标操作 |
| OTA 上传过程中建立第二个控制连接 | 拒绝：control_busy |
| 正常升级 | HTTP 200，ota_0 → ota_1，新构建指纹生效，ready=true，pending_verify=false |
| 故障镜像升级 | 接收及镜像校验成功，故障应用实际从 ota_0 启动 |
| 故障启动自检 | 预设缺失路径返回 404，应用标记无效并重启 |
| 自动回滚 | 回到 ota_1，运行原正常构建，ready=true，pending_verify=false |
| 清理故障镜像 | 再次 OTA 正常镜像，ota_1 → ota_0，并确认正常启动 |
| 最终 OTA 元数据 | 两个记录均 VALID（state=2），sequence 分别为 3 和 2 |
| 最终 Wi-Fi 配置 | magiclink_wifi 记录与初始备份完全一致，STA 已连接 |

正常 OTA 首次更新了构建指纹；最后一次将同一正常构建写入另一槽，覆盖故障镜像。没有烧录或复位 STM32 目标；测试中的 halt 请求是在维护状态下发出并被拒绝的。

## 故障注入方法与证据

独立源代码副本位于 `build-ota-fault-src/`，构建输出实际位于相邻目录 `../build-ota-fault/`。项目版本设为 `ota-rollback-test`，仅把启动自检中的 `/api/v1/status` 改为不存在的 `/api/v1/ota-test-missing`。生产源码中没有添加失败开关，也没有改变正常自检路径。

串口日志 `build/ota-validation/serial-fixed.log` 记录了以下顺序：

1. bootloader 从 0x10000 加载故障应用。
2. `App version: ota-rollback-test`。
3. `/api/v1/ota-test-missing` 返回 404。
4. 设备重启，bootloader 从 0x410000 加载原正常应用。

故障镜像构建指纹：`b9c612edb2f998ab180d5f5e5e92ae08cd32923f51926fddef8cb63396976f6d`。
故障测试 BIN SHA-256：`09fb65991ee47b2f4e9475fb9165adad85a013f131914f70fe6d7fd037d89484`。
该文件保存在 `build/ota-validation/FAILURE-TEST.bin`，只用于回滚测试，不能作为正常固件使用。

## 上板发现并修复的问题

1. 多个浏览器保留空闲 HTTP 连接后，原 7 个连接槽耗尽，新请求超时。启用 ESP-IDF HTTP server 的 `lru_purge_enable` 回收最久未使用的连接；IDF 明确排除异步请求，OTA worker 的连接不会被该机制回收。修复后完成整个测试。
2. 上传在接收正文前被拒绝时，原 `reject()` 返回 ESP_FAIL，立即关闭带未读数据的 TCP socket，客户端收到 ECONNRESET 而非 HTTP 错误。改为返回发送响应的结果，由 IDF 清理剩余请求正文；修复后 GDB 占用场景获得明确 HTTP 409。

生产构建和原有 OTA 主机测试（15 个上传场景、5 个启动场景、维护门控）通过。新增可复用脚本 `scripts/board-ota.mjs`，其上传通过网页使用的相同接口完成；不等价于浏览器按钮测试。

## 最终交付状态

- 正常镜像：`build-ota-board/magiclink.bin`，1,251,440 字节。
- ELF 构建指纹：`d9b3103c17a2f83dad01e7984f2243c1b257ea4b445669c2bd43f88c7c0874aa`。
- BIN SHA-256：`9df01e0258a6a09cbf68bc5f7da5d45ac68ca90bfe5dda3abce8efb75ecc3a3e`。
- 运行分区 ota_0；两槽均保存正常固件且元数据均有效。
- HTTP 状态：ready=true、pending_verify=false、maintenance=false；BMP 可用，controller=none。
- 原 Wi-Fi 配置保留；串口采集已停止，COM4 可供后续使用。

原始记录保存在 `build/ota-validation/`：USB 写入日志、NVS 比较、正常升级事件、回滚事件、串口日志和最终状态 JSON。网页按钮端到端验收、AP 路径和物理断电恢复尚未测试。
