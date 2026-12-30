"""Compile the production detach routines with a fake Cortex-M/F407 target."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1] / 'farpatch/blackmagic/src/target'
def function(file, signature):
    text = (root / file).read_text()
    start = text.index(signature + '\n{')
    end = text.index('\n}', start) + 2
    return text[start:end]

source = r'''
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#define CONFIG_BMDA 0
#define DEBUG_TARGET(...) ((void)0)
#define CORTEXM_FPB_COMP(i) (0x100 + (i))
#define CORTEXM_DWT_FUNC(i) (0x200 + (i))
#define CORTEXM_DEMCR 0x300
#define CORTEXM_DHCSR 0x301
#define CORTEXM_DHCSR_DBGKEY 0xa000
#define CORTEXM_DHCSR_C_DEBUGEN 1
#define CORTEXM_DHCSR_C_HALT 2
#define STM32F4_DBGMCU_CTRL 0x400
#define STM32F4_DBGMCU_APB1FREEZE 0x401
#define STM32F4_DBGMCU_CTRL_DBG_SLEEP 1
#define STM32F4_DBGMCU_CTRL_DBG_STANDBY 2
#define STM32F4_DBGMCU_CTRL_DBG_STOP 4
#define STM32F4_DBGMCU_APB1FREEZE_WWDG 1
#define STM32F4_DBGMCU_APB1FREEZE_IWDG 2
typedef struct { struct { unsigned breakpoints_available, watchpoints_available; } base; } cortexm_priv_s;
typedef struct { uint32_t ap_cortexm_demcr; } adiv5_access_port_s;
typedef struct target target_s;
struct target { void *priv; bool attached, flash_mode, error; void (*detach)(target_s *); void (*detach_preserve)(target_s *); bool (*check_error)(target_s *); };
static adiv5_access_port_s ap = { 42 };
static unsigned dhcsr_writes, cleanup_writes; static bool clock_enabled;
static adiv5_access_port_s *cortex_ap(target_s *t) { (void)t; return &ap; }
static uint32_t target_mem32_read32(target_s *t, uint32_t a) { (void)t; (void)a; return 0; }
static void target_mem32_write32(target_s *t, uint32_t a, uint32_t v) { (void)t; (void)v; if (a == CORTEXM_DHCSR) ++dhcsr_writes; else ++cleanup_writes; }
static void platform_target_clk_output_enable(bool enabled) { clock_enabled = enabled; }
static bool target_check_error(target_s *t);
'''
for file, sig in [('cortexm.c','void cortexm_detach_preserve(target_s *target)'), ('cortexm.c','void cortexm_detach(target_s *target)'), ('stm32f4.c','static void stm32f4_detach_cleanup(target_s *const target)'), ('stm32f4.c','static void stm32f4_detach_preserve(target_s *const target)'), ('stm32f4.c','static void stm32f4_detach(target_s *const target)'), ('target.c','void target_detach(target_s *target)'), ('target.c','bool target_detach_preserve(target_s *target)'), ('target.c','bool target_check_error(target_s *target)')]:
    source += '\n' + function(file, sig) + '\n'
source += r'''
static bool check(target_s *t) { return t->error; }
int main(void) {
 cortexm_priv_s priv = { .base = { 2, 2 } };
 target_s t = { .priv = &priv, .attached = true, .detach = stm32f4_detach, .detach_preserve = stm32f4_detach_preserve, .check_error = check };
 clock_enabled = true;
 assert(target_detach_preserve(&t)); assert(!t.attached && !clock_enabled && dhcsr_writes == 0 && cleanup_writes == 7);
 assert(!target_detach_preserve(&t));
 t.attached = true; t.flash_mode = true; assert(!target_detach_preserve(&t)); assert(t.attached && dhcsr_writes == 0);
 t.flash_mode = false; t.error = true; assert(!target_detach_preserve(&t)); assert(t.attached);
 t.error = false; assert(target_detach_preserve(&t)); assert(dhcsr_writes == 0);
 t.attached = true; target_detach(&t); assert(!t.attached && dhcsr_writes == 3);
 return 0;
}
'''
with tempfile.TemporaryDirectory() as d:
    c, exe = Path(d)/'detach.c', Path(d)/'detach.exe'
    c.write_text(source)
    subprocess.run(['gcc','-std=c11','-Wall','-Wextra','-Werror',str(c),'-o',str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
print('F407 detach policy test passed')
