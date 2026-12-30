# 使用指南（MagicLink 交接版）

> 本章节来自原 README 的「怎么操作」部分，完整步骤。


### 1. 接线

ESP32-S3 与 STM32 至少连接：

| ESP32-S3 | STM32 |
| --- | --- |
| SWDIO | SWDIO |
| SWCLK | SWCLK |
| GND | GND |

需要 UART 日志时再接：

| ESP32-S3 | STM32 |
| --- | --- |
| UART RX | STM32 UART TX |

当前 sdkconfig.defaults 使用 SWCLK = GPIO12、SWDIO = GPIO11。换板前先在 idf.py menuconfig 中确认并修改 GPIO。

### 2. 编译

安装 ESP-IDF 6.1 并导出环境：

    idf.py build

也可以使用工程脚本：

    powershell -ExecutionPolicy Bypass -File .\scripts\build.ps1 -IdfPath <ESP-IDF路径> -ToolsPath <ESP-IDF工具路径> -PythonEnvPath <ESP-IDF Python环境路径>

生成文件：build\magiclink.bin。

### 3. 烧录 ESP32-S3

这个交接包里已经带了可直接烧录的固件，位于 `build\` 目录下，不需要先自己编译。如果你只想直接用，做完本节和下一节“连接热点”就可以开始使用了。

本交接包的固件文件：

| 文件 | 大小 | 烧录地址 | 说明 |
| --- | --- | --- | --- |
| `build\bootloader\bootloader.bin` | 22,640 字节 | 0x0 | 引导程序 |
| `build\partition_table\partition-table.bin` | 3,072 字节 | 0x8000 | 分区表 |
| `build\magiclink.bin` | 1,333,264 字节 | 0x10000 | MagicLink 应用 |
| `build\ota_data_initial.bin` | 8,192 字节 | 0x810000 | OTA 数据初始值 |

Flash 参数：`--flash-mode dio --flash-size 16MB --flash-freq 80m`（同 `build\flasher_args.json`）；芯片 ESP32-S3。

只需要 Python 3 和 esptool，不需要安装 ESP-IDF：

    pip install esptool

如果你已经装了 ESP-IDF，也可以直接用它的 `python -m esptool`。把下面命令里的 `COM7` 换成你电脑上的串口（Windows 在“设备管理器 → 端口(COM 和 LPT)”里看，Linux 一般是 `/dev/ttyUSB0`，macOS 一般是 `/dev/cu.usbmodem*`）。

首次烧录完整固件（Windows 命令提示符，`^` 是续行符）：

    python -m esptool --chip esp32s3 -p COM7 -b 460800 write_flash --flash-mode dio --flash-size 16MB --flash-freq 80m ^
      0x0 build\bootloader\bootloader.bin ^
      0x8000 build\partition_table\partition-table.bin ^
      0x10000 build\magiclink.bin ^
      0x810000 build\ota_data_initial.bin

PowerShell 里续行符是反引号，不要写 `^`：

    python -m esptool --chip esp32s3 -p COM7 -b 460800 write_flash --flash-mode dio --flash-size 16MB --flash-freq 80m `
      0x0 build\bootloader\bootloader.bin `
      0x8000 build\partition_table\partition-table.bin `
      0x10000 build\magiclink.bin `
      0x810000 build\ota_data_initial.bin

也可以直接在工程根目录用 `build\flash_args` 的内容核对地址，或用 ESP-IDF 的 `idf.py -p COM7 flash`（需要在已配置好的 ESP-IDF 环境里执行）。

之后只更新应用（分区表和 bootloader 不变时）：

    python -m esptool --chip esp32s3 -p COM7 -b 460800 write_flash --flash-mode dio --flash-size 16MB --flash-freq 80m 0x10000 build\magiclink.bin

烧录完成按一下 ESP32-S3 的 RST 或重新上电。如果连不上芯片，按住 BOOT 再按 RST 进入下载模式后重试。

### 4. 连接热点

ESP32 上电后默认热点（首次烧录或清空 NVS 后）：

    SSID: MagicLink-<MAC后3字节>
    密码: magiclink
    地址: 192.168.4.1

例如 MAC 后 3 字节是 F7840C，热点名就是 MagicLink-F7840C。热点名末尾的后三位来自板子 MAC，烧录完成后在电脑或手机的 Wi-Fi 列表里找以 `MagicLink-` 开头的热点，用密码 `magiclink` 连接。

连接成功后浏览器打开 http://192.168.4.1/，不需要连外网，也不需要装额外软件。手机、平板、另一台电脑连上同一个热点后直接打开这个地址也能用。热点内还可用通用名 http://magiclink.lan/，以及每板专属 http://magiclink-<device_id>.lan/（例如 F7840C → http://magiclink-f7840c.lan/，device_id 是 MAC 后 3 字节的小写十六进制）。

如果找不到热点：先确认供电并按过 RST，再重新扫描 Wi-Fi；如果之前改过热点名或密码，请用改过的名字和密码连接（配置保存在 NVS，掉电不丢）。

如果电脑反复扫描不到（但串口日志显示 `AP started` / `mode : softAP`）：**别急着怀疑固件**，先确认电脑网卡能不能扫到 2.4GHz——用 `netsh wlan show networks mode=bssid` 看所列网络的 Band。如果全是 `5 GHz`，说明这台电脑此刻只扫描 5GHz，而热点是 2.4GHz（信道 1/6/11），扫不到是正常现象。换一台手机/电脑扫，或临时把电脑网卡「首选频带」设为 2.4GHz 再扫。热点本身是否修复的根因与自检方法见 `docs/ap-ssid-disappear-fix.md`。

### 5. 修改热点名

每块 ESP32 装到不同车之前，先把热点名改成容易认的名字。

网页操作：连接该 ESP32 热点 → 打开 http://192.168.4.1/ → 连接控制会话 → 进入设备 → 网络 → 修改 AP SSID，例如 MagicLink-Bubing-01 → 保存并应用 → 热点会在约 750 ms 后重启，重新连接新的热点名。

接口操作：

    PUT /api/v1/network
    X-MagicLink-Connection: <当前控制连接ID>
    X-MagicLink-Request: <唯一请求ID>
    Content-Type: application/json

    {
      "ap": {
        "ssid": "MagicLink-Bubing-01",
        "password": "magiclink",
        "channel": 1
      }
    }

修改结果保存在 NVS，掉电不丢。建议命名：MagicLink-Bubing-01、MagicLink-Bubing-02、MagicLink-Shaobing-01。

### 6. 查看设备状态

    curl http://192.168.4.1/api/v1/status
    curl http://192.168.4.1/api/v1/capabilities
    curl http://192.168.4.1/api/v1/network

/api/v1/network 可以确认当前热点名称、当前信道、STA 状态和 device_id。

### 7. 连接和操作 STM32

网页里进入探针页面点击连接目标。也可以用接口：

    curl -X POST http://192.168.4.1/api/v1/target/connect
    curl -X POST http://192.168.4.1/api/v1/target/halt
    curl -X POST http://192.168.4.1/api/v1/target/resume
    curl -X POST http://192.168.4.1/api/v1/target/reset
    curl -X POST http://192.168.4.1/api/v1/target/disconnect

### 8. GDB 调试

GDB 连接地址：192.168.4.1:3333。

VS Code Cortex-Debug 选择外部 GDB Server，例如：

    {
      "servertype": "external",
      "gdbPath": "arm-none-eabi-gdb",
      "serverArgs": [],
      "gdbTarget": "192.168.4.1:3333"
    }

常用操作：

    target extended-remote 192.168.4.1:3333
    break main
    continue
    load
    monitor reset

硬件断点用 hbreak main，软件断点用 break main。

### 9. 烧录 STM32 固件

网页方式：打开 http://192.168.4.1/ → 探针页面 → 选择 ELF 文件 → 点击开始烧录 → 等待烧录和校验完成。

命令行：

    node scripts/api-flash.mjs http://192.168.4.1 path/to/firmware.elf --verbose

GDB：

    target extended-remote 192.168.4.1:3333
    load path/to/firmware.elf

### 10. 查看 RTT / UART 日志

网页：进入终端页面 → 在通道配置里启用 RTT 或 UART → 选择日志通道 → 查看日志。

接口配置 RTT：

    curl -X PUT http://192.168.4.1/api/v1/rtt/config
      -H "X-MagicLink-Connection: <控制连接ID>"
      -H "X-MagicLink-Request: rtt-1"
      -H "Content-Type: application/json"
      -d "{\"enabled\":true,\"channels\":[{\"id\":0,\"usage\":\"log\"}]}"

订阅原始流：

    node scripts/api-stream.mjs http://192.168.4.1 rtt/up/0 --log --seconds 10
    node scripts/api-stream.mjs http://192.168.4.1 uart/0/rx --log --seconds 10

### 11. 查看波形

网页：进入终端页面 → 绘图卡片选择数据来源 → 选择 JustFloat 或 CSV → 点击订阅 → 查看曲线，可暂停、清空、隐藏曲线和导出 CSV。

命令行：

    node scripts/api-stream.mjs http://192.168.4.1 rtt/up/1 --seconds 10

### 12. 观测内存变量

网页：进入探针页面 → 在变量采样中上传 ELF 或填写地址和类型 → 选择变量 → 设置采样周期 → 启动采样。

按 ELF 变量名：上传目标 ELF，网页解析 DWARF，选择全局变量或静态变量，创建采样并订阅。

按地址：

    node scripts/api-stream.mjs http://192.168.4.1 memory --address 0x2000F000 --period 10000 --type u32 --seconds 10

### 13. 配置 STA 连接路由器

网页：设备 → 网络 → 扫描附近 Wi-Fi → 选择 SSID → 输入密码 → 保存并应用。

接口：

    PUT /api/v1/network
    X-MagicLink-Connection: <当前控制连接ID>
    X-MagicLink-Request: sta-1
    Content-Type: application/json

    {
      "sta": {
        "enabled": true,
        "ssid": "RouterName",
        "password": "router-password"
      }
    }

接入路由器后，同一 Wi-Fi 内的电脑可以用每板专属地址 `http://magiclink-<device_id>.local/` 访问该板（`device_id` 是 `GET /api/v1/network` 返回的 6 位十六进制，转小写，例如 `F7840C` → `magiclink-f7840c.local`），也可以用路由器分配的 IP。多块板在同一路由器下时域名互不冲突。

### 14. OTA 升级 ESP32 固件

网页：设备 → 固件更新 → 选择固件 → 上传升级。升级完成后设备自动重启。


### 15. 车队（多车）使用

多台 MagicLink 同时用于现场时，每台可用三个东西识别：

| 标识 | 来源 | 是否稳定 |
| --- | --- | --- |
| `device_id` / `dev_id` | MAC 后 3 字节（如 `F7840C` / `f7840c`） | 固定 |
| 热点名 / mDNS | `MagicLink-F7840C`、`magiclink-f7840c.local` | 固定 |
| `car`（车号） | 写入 NVS，重启保留 | 由用户指定 |

推荐流程：

1. 先连热点或路由器，打开 `http://192.168.4.1/` （或 `http://<sta.ip>/`）；
2. 写车号：

    ```bash
    node scripts/board-fleet-identity.mjs A123 http://192.168.4.1
    ```

   它会自己建立 WebSocket 控制连接并 `PUT /api/v1/fleet/identity {"car":"A123"}`；连同一路由器时把地址换成 `http://<sta.ip>` 或 `http://magiclink-f7840c.local`。
3. 查看车队列表与自身身份：`GET /api/v1/fleet`（返回 `fleet.self`、`fleet.nodes`、`fleet.count`）；
4. 多人/AI 共用一块板前，先申请租约：

    ```bash
    curl -s -X POST http://192.168.4.1/api/v1/fleet/lease \
      -H 'Content-Type: application/json' -H 'X-MagicLink-Connection: <conn>' \
      -H 'X-MagicLink-Request: lease-1' \
      -d '{"owner":"tuner-1","seconds":60}'
    ```

   之后所有控制面写操作（烧录、复位、改网络、采样等）都要带 `X-MagicLink-Lease: tuner-1`，否则返回 `409 lease_required`；用完 `DELETE /api/v1/fleet/lease {"owner":"tuner-1"}` 或等 60 秒过期。
5. 车号、租约、UDP 42525 广播与 AI 接管细节：见 [FLEET-MDNS.md](FLEET-MDNS.md)、[FLEET-AI-OPERATIONS.md](FLEET-AI-OPERATIONS.md)。
6. 现场提醒：AP 热点名不会自动跟随车号变化；车多时建议统一让板子 STA 连同一路由器，用 `magiclink-<id>.local` 或 IP 找车；多车同时在场时租约默认 60 秒，最长 600 秒。
