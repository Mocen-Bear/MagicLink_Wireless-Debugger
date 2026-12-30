# 2026-11-15 目标烧录与 Cortex-Debug 上板验证

沿用 ESP32-S3 DevKitC、SWCLK=GPIO12、SWDIO=GPIO11、共地；BMP 识别 STM32F40x M4。此次获得用户授权验证目标烧录，先备份首扇区，再使用无外设输出的专用测试 ELF，完成后恢复原固件。

## 目标烧录

- 将 0x08000000–0x08004000 的 16 KiB 原始内容保存至 build/target-validation/original-sector0.bin，并生成恢复 ELF。测试镜像限制在这一扇区内，其余目标 Flash 不参与擦写。
- 使用生产网页同一套 parseElf、normalizeFlashSegments 和 manifest 生成请求；ELF 同时包含 Flash 代码段及 RAM 初始化数据的 Flash 加载段。
- 规范化后的 9,216 字节单段通过 HTTP 流式上传，跨越 4 KiB 接收缓冲；设备返回 succeeded、bytes_written=9216，内部 SHA-256 和写后读回校验成功。
- 烧录后在目标运行中读取 RAM：初始化标记为 0x53443332，间隔 100 ms 的计数值发生变化，确认数据初始化及默认复位运行生效。
- Cortex-Debug 的原生 BMP 控制器调用 GDB load，同一测试 ELF 的代码及数据加载通过。

此次没有验证掉电、上传中断、校验失败、跨扇区擦除及整片固件烧录；不能据此声称所有失败恢复或 Flash 容量均已覆盖。

## Cortex-Debug

本机安装版本为 1.12.1，Arm GNU GDB 为 16.3.90。通过该扩展实际的 dist/debugadapter.js 和 Debug Adapter Protocol 发起测试，复用原生 BMP 控制器；没有模拟适配器或 GDB Server。此处验证的是实际调试适配器协议链路，没有执行 VS Code 图形界面的手工验收。

AP 地址及 Magician STA 地址的调试均已通过。最终局域网复测结果：

- servertype=bmp，BMPGDBSerialPort=192.168.2.139:3333，SWD，targetId=1。
- launch 连接、扫描、attach、GDB load 和软件复位通过。
- validation_step 的 Flash 硬件断点验证并实际命中；停止帧位于 0x08000042，调用栈包含 Reset_Handler。
- watch 求值 validation_cookie 得到 0x53443332；读取 72 项寄存器。
- 清除测试断点后执行 next，收到 reason=step 的源码级单步停止事件，随后正常 disconnect。

最初使用 external 配置时，错误地把 monitor reset 当作复位并保持连接，导致后续断点插入失败。BMP 的该命令语义是释放目标列表并脉冲 nRST；不是 OpenOCD 的 reset halt。最终使用原生 BMP 模式及其 SoftwareReset，并在启动前启用 reset vector catch。没有为此改写上游断点实现。

.vscode/launch.json 保留原配置并新增 MagicLink: Cortex-Debug Attach 和 MagicLink: Cortex-Debug Flash and Debug。启动时提示输入地址和目标 ELF；Flash and Debug 会改写该 ELF 对应目标 Flash，Attach 不执行 load。调试会占用单控制者，使用前关闭网页控制连接。Arm 工具链需在 PATH 或 Cortex-Debug 设置中可用。

## Magician 网络

按用户要求将 ESP32 的 STA 配置为 Magician，保存于 NVS。验证返回 connected=true、last_apply_error=ESP_OK，当前 DHCP 地址为 192.168.2.139，AP MagicLink-2A959C 仍开启。电脑保持连接 Magician，可通过 http://192.168.2.139 访问网页，GDB 使用同地址的 3333 端口。DHCP 地址可能变化，启动配置会提示输入。

Wi-Fi 密码仅在本机进程内读取并提交设备，没有输出到日志或写入仓库文件。

## 恢复与最终状态

测试后使用备份恢复整个首扇区，再导出同一区域比对。最终两份文件均为 16,384 字节，SHA-256 一致：

66a7f9a93b11ce1c9941acd4c4815326584c65ec41c117ceb9c7e12c58cc3238

恢复后通过 AIRCR 执行系统复位并 detach；运行核对曾读到原程序 PC=0x0800B238 和有效 RTT 头。最终状态 API 返回 target_state=disconnected、controller=none。最初一次 3 秒 RTT 恢复检查没有收到包，因此不将其计为重启后 RTT 恢复通过；后续直接读取原固件 PC 和 RTT 头确认其运行。

测试中一次后续 AP 访问无响应，通过只重启 ESP32 恢复。该现象尚未完成根因定位，长时间稳定性不能算通过；本次 Magician 局域网适配器测试正常完成。

## 复现材料

- tests/hardware/stm32f407/main.c 与 link.ld：仅循环更新 RAM 变量，额外 8 KiB 只读数据用于跨缓冲验证。
- scripts/board-flash.mjs：复用生产 ELF 解析和清单，验证流式烧录、初始化与运行。第一个参数为 HTTP 地址，第二个为测试 ELF；限制镜像在首扇区。
- scripts/board-cortex-debug.mjs：真实 Cortex-Debug DAP 测试，第一个参数为 GDB 地址；支持 CORTEX_DEBUG_PATH、ARM_GDB_PATH 指定本机工具。会执行 load，不能直接用于需要保留的目标而不备份。
- scripts/board-network.mjs：从进程环境接收配网密码，配置 STA 并获取地址，不输出密码。
- build/target-validation/http-flash.log、cortex-debug-lan.log、cortex-dap.json、restore.log、original-runtime.log：原始证据，均位于忽略的 build/。

脚本不会自动备份或恢复目标。重复测试前必须备份所有将被擦除的扇区并准备恢复流程，不应使用上次备份覆盖已经更新的目标固件。

构建测试 ELF：

```powershell
New-Item -ItemType Directory -Force build/target-validation
arm-none-eabi-gcc -mcpu=cortex-m4 -mthumb -g3 -gdwarf-4 -Og -ffreestanding -fno-builtin -nostdlib '-Wl,--build-id=none' -T tests/hardware/stm32f407/link.ld tests/hardware/stm32f407/main.c -o build/target-validation/test.elf
```
