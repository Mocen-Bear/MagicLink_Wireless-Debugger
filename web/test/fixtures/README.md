# DWARF test fixtures

`variables.c` is a small original test program for the browser DWARF reader. The ELF files are test data only; they are not firmware for flashing. They cover globals, file and function statics, arrays, structures, floating point, an enum, and a pointer.

Generated from the `web` directory using Arm GNU Toolchain 15.3.Rel1 (Build arm-15.149), `arm-none-eabi-gcc 15.3.1 20260627`. In PowerShell, replace `$gcc` with the path to that toolchain's compiler:

```powershell
$gcc = 'C:\Program Files\Arm\GNU Toolchain mingw-w64-x86_64-arm-none-eabi\bin\arm-none-eabi-gcc.exe'
$prefix = (Get-Location).Path.Replace('\', '/')
foreach ($version in 4, 5) {
    & $gcc -mcpu=cortex-m4 -mthumb "-gdwarf-$version" -O0 -nostdlib "-fdebug-prefix-map=$prefix=." '-Wl,-Ttext=0x08000000,-Tdata=0x20000000,-e,main' test/fixtures/variables.c -o "test/fixtures/dwarf$version.elf"
}
```

The prefix mapping sets `DW_AT_comp_dir` to `.` instead of embedding the build machine's project path. Compiler versions can produce different binary files or DWARF forms.

