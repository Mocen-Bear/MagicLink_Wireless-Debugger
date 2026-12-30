$ErrorActionPreference='Stop'
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$src = Join-Path $root 'src\main.c'
$ld = Join-Path $root 'link.ld'
$out = Join-Path $root 'build'
New-Item -ItemType Directory -Path $out -Force | Out-Null
$elf = Join-Path $out 'stm32_target_test.elf'
& arm-none-eabi-gcc -mcpu=cortex-m4 -mthumb -O1 -g -ffreestanding -nostdlib -fno-builtin -Wall -Wextra `
  -T $ld $src -o $elf -lgcc
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& arm-none-eabi-objcopy -O binary $elf (Join-Path $out 'stm32_target_test.bin')
& arm-none-eabi-size $elf
& arm-none-eabi-nm -C $elf | Select-String 'wave_|heartbeat|magic|test_array'
