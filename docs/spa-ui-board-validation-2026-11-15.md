# SvelteKit SPA 界面上板验证（2026-11-15）

## 部署

板卡为 COM4 上的 ESP32-S3，MAC `7C:4F:AD:2A:95:9C`，STA 地址 `http://192.168.2.139`。沿用 `build/ota-board.sdkconfig`，BMP 启用，SWCLK GPIO12、SWDIO GPIO11，16 MiB Flash，双槽 OTA 布局。

使用 ESP-IDF 6.1 构建 `build-ota-board`，应用大小 1,312,784 字节，4 MiB 应用分区剩余约 69%。通过 USB 只向当前 `ota_0` 的 `0x10000` 写入应用，esptool 读回哈希校验通过；未写入 bootloader、分区表、otadata 或 NVS，未烧录 STM32，也未触发 OTA。

- ELF / 运行构建指纹：`e0cb44235b7c3181d86e5f24a01eb42902c9c55f7cbd49e142940f0c9d0c82dc`。
- BIN SHA-256：`c1da88978bcc2a04688fe49e38ce33452806b3fe9f134476d2f1b04b61330bbf`。
- 正常启动后 `ready=true`、`pending_verify=false`、`maintenance=false`；原 STA 网络可继续访问，无需重新配网。

部署前读取当前应用的串口备份因传输中断失败，未使用不完整文件。核对已有正常镜像 `build/ota-validation/normal.bin` 中的 ELF 指纹与部署前设备返回的 `d9b3103c17a2f83dad01e7984f2243c1b257ea4b445669c2bd43f88c7c0874aa` 一致后，将其复制到 `build/ui-validation/pre-ui-confirmed.bin` 作为应用恢复副本。本轮未读取或比较 NVS 字节。

## 验证范围

运行 `node scripts/board-web.mjs http://192.168.2.139`，浏览器直接从设备加载网页，不使用模拟 API。

- 设备实际运行的构建指纹与本地 ELF SHA-256 一致。
- 设备提供的全部 22 个静态文件，经 HTTP 解压后与 `web/dist/` 文件逐字节一致。
- 四个功能页面的 Hash 路由、标题及共享导航正常；切换页面不重新加载文档，观察模式始终只建立一个 WebSocket。
- 观察连接超过 32 秒后仍有效，跨过设备 30 秒失活窗口；浏览器验证期间没有设备重启。
- 在目标烧录页仅本地选择测试 ELF，回到工作台仍能读取 11 个变量选项（含展开子项），未点击开始烧录。
- 测试 ELF 来自 DWARF fixture 的内存副本，仅为浏览器校验补充 `.data` 的 Flash 加载地址，不保存为可交付目标固件，不发送给设备。
- 390 × 844 手机视口下，四页均无页面级横向溢出；固件升级页刷新后能按 Hash 深链接重新加载。
- 刷新后的新会话没有控制权，上传更新按钮禁用；浏览器未捕获未处理异常。
- 验证结束关闭浏览器，设备 `controller=none`、`maintenance=false`，目标保持 `disconnected`。

本轮验证的是设备实际提供的新界面、静态资源、观察连接和本地解析。未操作目标连接、暂停、复位或烧录，未应用 Wi-Fi / UART / RTT 设置，未创建采样，未测试真实日志/波形数据，也未执行 OTA 上传。真实数据流跨页保留已有模拟设备浏览器回归，本轮不将其列为硬件数据采集验收。

## 本地证据

以下文件位于忽略的 `build/ui-validation/`：

- `usb-flash.log`：应用写入和哈希校验。
- `web-test.log`、`web-events.json`：真实 HTTP / 浏览器测试结果。
- `desktop-board.png`、`mobile-board.png`：板上页面截图。
- `pre-ui-confirmed.bin`：与部署前运行构建匹配的正常应用恢复副本。

浏览器脚本需要先安装 `web/` 的开发依赖和 Playwright Chromium。脚本会选择本地测试 ELF 以验证解析，但不会执行修改设备配置、目标 Flash 或 OTA 的操作。

## 文件拖放与解析模块复验

同日再次通过 COM4 仅更新 `ota_0` 应用，写入哈希校验通过。新镜像为 1,315,216 字节，运行构建指纹为 `91e992c1cc30bd82249edec293018a604eb1d585946b9f7440cea84bfda72022`，与本地 ELF SHA-256 一致。部署前正常应用副本保存在 `build/drop-validation/pre-drop.bin`；未更新 NVS、分区表、bootloader 或 otadata。

本次将 BIN 的大小、镜像 magic 和摘要计算提前到选择文件时执行，复用独立 `files.ts` 模块；用户点击上传时仍按当前分区容量再次检查。该本地检查不替代设备端完整 ESP 镜像、芯片和项目匹配校验。

执行 `node scripts/board-file-drop.mjs http://192.168.2.139`，浏览器从真实设备加载网页，以 `DataTransfer` 分发拖入和放下事件，验证结果如下：

| 项目 | 结果 |
| --- | --- |
| 拖入高亮 | 拖入时背景高亮，放下后进入选择流程 |
| ELF 扩展名及内容错误 | `.txt` 显示格式错误；无效 `.elf` 报 ARM ELF32 格式错误，烧录按钮禁用 |
| ELF 拖放解析 | 测试副本解析 2 个 Flash 段，跨页后保留 11 个变量选项（含展开子项） |
| 文件选择器 | 使用文件选择器更换 ELF，复用同一解析入口，通过 |
| BIN 内容检查 | `.bin` 的错误 magic、过小文件和大于实际 4 MiB 分区容量的文件均被拒绝 |
| 有效 BIN | 拖入本次构建的应用 BIN，显示本地校验通过；未连接控制模式时上传按钮禁用 |
| 手机布局 | 390 × 844 视口下拖放区没有页面级横向溢出 |
| 无自动上传 | 捕获的非 GET / HEAD 请求为 0，OTA 接收字节数仍为 0 |
| 页面稳定性 | 无未处理浏览器异常；设备 boot ID 未变、ready=true |
| 静态资源 | 实际设备的 23 个静态文件与 `web/dist/` 逐字节一致 |

本轮未建立目标连接、未操作 STM32、未修改网络或采集配置、未点击烧录或 OTA 上传。结束时 `controller=none`、`target_state=disconnected`、OTA `state=idle`。本次为浏览器自动化拖放事件验收，未进行人工操作系统桌面文件拖拽验收。

本地证据目录 `build/drop-validation/` 包含 `build.log`、`flash.log`、`browser.log`、`events.json`、`static-check.json`、`elf-drop.png` 和 `bin-drop-mobile.png`。模拟设备回归同步通过：22 项单元测试、4 项浏览器测试；Svelte 类型检查零错误、零警告。
