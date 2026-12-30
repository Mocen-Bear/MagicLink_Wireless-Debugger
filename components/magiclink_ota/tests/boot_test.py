"""Exercise the production boot-confirmation decision with injected probe failures."""
from pathlib import Path
import subprocess, tempfile
src=(Path(__file__).resolve().parents[1]/'magiclink_ota.c').read_text(encoding='utf-8')
start=src.index('static void verify_boot(');end=src.index('\nesp_err_t magiclink_ota_ready',start)
pre=r'''
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <setjmp.h>
#include <stdio.h>
#define ESP_OK 0
#define pdMS_TO_TICKS(x) (x)
#define portENTER_CRITICAL(x) ((void)0)
#define portEXIT_CRITICAL(x) ((void)0)
static void *boot_timer;
static bool boot_ready,pending,web_ok,status_ok;
static int confirms,rollbacks,restarts,stops,deletes,confirm_error;
static jmp_buf done;
static void vTaskDelay(int ms) {(void)ms;}
static bool pending_verify(void){return pending;}
static bool probe(const char *url){return url[17]==0?web_ok:status_ok;}
static int esp_ota_mark_app_valid_cancel_rollback(void){confirms++;return confirm_error;}
static void esp_ota_mark_app_invalid_rollback_and_reboot(void){rollbacks++;longjmp(done,1);}
static void esp_restart(void){restarts++;longjmp(done,1);}
static void esp_timer_stop(void *p){(void)p;stops++;}
static void esp_timer_delete(void *p){(void)p;deletes++;}
static void vTaskDelete(void *p){(void)p;longjmp(done,1);}
'''
post=r'''
int main(void){
 for(int mode=0;mode<5;mode++){
  confirms=rollbacks=restarts=stops=deletes=confirm_error=0;
  pending=true;web_ok=status_ok=true;boot_ready=false;boot_timer=(void*)1;
  if(mode==1)web_ok=false;
  if(mode==2)status_ok=false;
  if(mode==3)confirm_error=1;
  if(mode==4)pending=false;
  if(!setjmp(done))verify_boot(NULL);
  if(mode==0){assert(boot_ready&&confirms==1&&rollbacks==0&&stops==1&&deletes==1);}
  if(mode==1||mode==2){assert(!boot_ready&&confirms==0&&rollbacks==1);}
  if(mode==3){assert(!boot_ready&&confirms==1&&rollbacks==1);}
  if(mode==4){assert(boot_ready&&confirms==0&&rollbacks==0);}
 }
 puts("Boot verification: 5 confirmation/rollback scenarios passed");
}
'''
with tempfile.TemporaryDirectory(prefix='magiclink-boot-test-') as tmp:
 p=Path(tmp);(p/'test.c').write_text(pre+src[start:end]+post,encoding='utf-8')
 subprocess.run(['gcc','-std=c11','-Wall','-Wextra','-Werror',str(p/'test.c'),'-o',str(p/'test.exe')],check=True)
 subprocess.run([str(p/'test.exe')],check=True)
