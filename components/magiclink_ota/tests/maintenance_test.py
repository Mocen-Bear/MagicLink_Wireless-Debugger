"""Compile production owner/maintenance code with minimal host platform headers."""
from pathlib import Path
import subprocess, tempfile
root=Path(__file__).resolve().parents[3]
with tempfile.TemporaryDirectory(prefix='magiclink-maintenance-') as tmp:
 p=Path(tmp);(p/'freertos').mkdir()
 (p/'esp_err.h').write_text('''#pragma once
 typedef int esp_err_t;
 #define ESP_OK 0
 #define ESP_ERR_INVALID_ARG 1
 #define ESP_ERR_INVALID_STATE 2
 #define ESP_ERR_NOT_SUPPORTED 3
 ''')
 (p/'sdkconfig.h').write_text('')
 (p/'freertos/FreeRTOS.h').write_text('')
 (p/'freertos/portmacro.h').write_text('''typedef int portMUX_TYPE;
 #define portMUX_INITIALIZER_UNLOCKED 0
 #define portENTER_CRITICAL(x) ((void)(x))
 #define portEXIT_CRITICAL(x) ((void)(x))
 ''')
 (p/'test.c').write_text('''#include <assert.h>
 #include <stdio.h>
 #include "magiclink_debug.h"
 static int maintenance_events;
 static bool maintenance_last;
 static void maintenance_changed(bool active) {
   ++maintenance_events;
   maintenance_last = active;
 }
 int main(void) {
   magiclink_debug_set_maintenance_callback(maintenance_changed);
   assert(maintenance_events==0);
   assert(magiclink_debug_maintenance_begin(1)!=ESP_OK);
   assert(maintenance_events==0);
   assert(magiclink_debug_control_acquire(MAGICLINK_OWNER_GDB,9)==ESP_OK);
   assert(magiclink_debug_maintenance_begin(9)!=ESP_OK);
   magiclink_debug_control_release(MAGICLINK_OWNER_GDB,9);
   assert(magiclink_debug_control_acquire(MAGICLINK_OWNER_WS,1)==ESP_OK);
   assert(magiclink_debug_exclusive_acquire(MAGICLINK_OWNER_WS,1)==ESP_OK);
   assert(magiclink_debug_maintenance_begin(1)!=ESP_OK);
   magiclink_debug_exclusive_release(MAGICLINK_OWNER_WS,1);
   assert(magiclink_debug_operation_begin());
   assert(magiclink_debug_maintenance_begin(1)==ESP_OK);
   assert(maintenance_events==1 && maintenance_last);
   assert(!magiclink_debug_operations_idle());
   assert(!magiclink_debug_operation_begin());
   assert(magiclink_debug_exclusive_acquire(MAGICLINK_OWNER_WS,1)!=ESP_OK);
   magiclink_debug_control_release(MAGICLINK_OWNER_WS,1);
   assert(magiclink_debug_maintenance_active());
   assert(magiclink_debug_control_acquire(MAGICLINK_OWNER_GDB,2)!=ESP_OK);
   assert(magiclink_debug_control_acquire(MAGICLINK_OWNER_WS,2)!=ESP_OK);
   magiclink_debug_operation_end();
   assert(magiclink_debug_operations_idle());
   magiclink_debug_maintenance_end();
   assert(maintenance_events==2 && !maintenance_last);
   magiclink_debug_maintenance_end();
   assert(maintenance_events==2);
   assert(magiclink_debug_operation_begin());
   magiclink_debug_operation_end();
   assert(magiclink_debug_control_acquire(MAGICLINK_OWNER_GDB,2)==ESP_OK);
   magiclink_debug_set_maintenance_callback(NULL);
   puts("Maintenance admission, drain, exclusive flash and disconnect tests passed");
 }
 ''')
 subprocess.run(['gcc','-std=c11','-Wall','-Wextra','-Werror','-I'+str(p),'-I'+str(root/'components/magiclink_debug/include'),str(p/'test.c'),str(root/'components/magiclink_debug/magiclink_debug.c'),'-o',str(p/'test.exe')],check=True)
 subprocess.run([str(p/'test.exe')],check=True)
