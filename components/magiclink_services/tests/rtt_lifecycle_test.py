import os, pathlib, shutil, subprocess, tempfile
root=pathlib.Path(__file__).resolve().parents[3]
s=(root/'components/magiclink_services/magiclink_services.c').read_text(encoding='utf-8')
a=s.index('static void rtt_task('); b=s.index('{',a); depth=1; i=b+1
while depth:
 if s[i]=='{': depth+=1
 elif s[i]=='}': depth-=1
 i+=1
function=s[a:i]
pre=r'''
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>
#include <setjmp.h>
#include <assert.h>
#define ESP_OK 0
#define pdTRUE 1
#define portMAX_DELAY 1000000
#define pdMS_TO_TICKS(x) (x)
#define portENTER_CRITICAL(x) ((void)(x))
#define portEXIT_CRITICAL(x) ((void)(x))
typedef int esp_err_t;
typedef struct {bool rtt_sub[2];} session_t;
typedef struct {bool enabled,bound,fixed_invalidated,wait_running;uint32_t fixed_cb,search_start,search_end,period,epoch,revision,mask,selected_mask;uint32_t stream[2],sequence[2];uint64_t position[2];char usage[2][5];const char *state;} rtt_service_t;
typedef struct {bool target_connected;uint32_t target_epoch;} magiclink_debug_status_t;
static rtt_service_t rtt_service;static session_t sess,*sessions[4];static int session_lock;static uint32_t stream_counter;static uint8_t rtt_received[2][1024];static size_t rtt_received_length[2];static bool rtt_received_overflow[2];
static jmp_buf done;static uint64_t now;static int waits,limit,scenario,starts,polls,published,events;static uint64_t start_times[32];static bool running,found,flashing,connected;static uint32_t epoch;
static int64_t esp_timer_get_time(void){return now;}
static void magiclink_rtt_stop(void){}
static magiclink_debug_status_t magiclink_debug_status(void){return (magiclink_debug_status_t){connected,epoch};}
static bool flash_active(void){return flashing;}
static bool magiclink_debug_maintenance_active(void){return scenario==8;}
static void vTaskDelay(uint32_t ticks){waits++;now+=(uint64_t)ticks*1000;if(waits>=limit)longjmp(done,1);}
static void rtt_unbind_revision(const char *state,const char *reason,uint32_t rev){(void)reason;if(rtt_service.revision==rev){rtt_service.bound=false;rtt_service.state=state;}}
static int magiclink_debug_running(bool *out){*out=running;return 0;}
static void rtt_receive(uint32_t c,const uint8_t *d,size_t n,void *x){(void)c;(void)d;(void)n;(void)x;}
static int magiclink_rtt_start(uint32_t a,uint32_t b,uint32_t c,uint32_t d,void (*cb)(uint32_t,const uint8_t*,size_t,void*),void *ctx){(void)a;(void)b;(void)c;(void)d;(void)cb;(void)ctx;if(starts<32)start_times[starts]=now;starts++;return scenario==2?-1:0;}
static void magiclink_rtt_set_channels(uint32_t mask){(void)mask;}
static int magiclink_rtt_poll(void){polls++;if(scenario==5&&polls==1){rtt_received_length[0]=1;rtt_service.revision++;found=false;}return 0;}
static bool magiclink_rtt_found(void){return found;}
static uint32_t magiclink_rtt_channel_mask(void){return 3;}
static void broadcast_event_source(const char*a,uint32_t b,const char*c,const char*d){(void)a;(void)b;(void)c;(void)d;events++;}
static void broadcast_event(const char*a,uint32_t b,const char*c){(void)a;(void)b;(void)c;}
static void publish_stream(const uint8_t*a,size_t b,int c,uint32_t d,uint32_t e,uint64_t f,uint64_t g,unsigned h){(void)a;(void)b;(void)c;(void)d;(void)e;(void)f;(void)g;(void)h;published++;}
static void ulTaskNotifyTake(int clear,uint32_t ticks){(void)clear;waits++;now+=(uint64_t)ticks*1000;if(scenario==3&&waits==7)sess.rtt_sub[0]=true;if(scenario==4&&waits==3)running=true;if(scenario==6&&waits==2)flashing=false;if(scenario==6&&waits==4)running=true;if(scenario==7&&waits==3)running=true;if(waits>=limit)longjmp(done,1);}
'''
post=r'''
static void reset(int sc,int count){memset(&rtt_service,0,sizeof(rtt_service));memset(&sess,0,sizeof(sess));sessions[0]=&sess;rtt_service.enabled=true;rtt_service.revision=1;rtt_service.epoch=1;rtt_service.period=1000000;rtt_service.state="searching";rtt_service.selected_mask=3;now=1;waits=starts=polls=published=events=0;limit=count;scenario=sc;running=true;found=false;flashing=false;connected=true;epoch=1;}
static void run(void){if(!setjmp(done))rtt_task(NULL);}
int main(void){reset(1,4);run();assert(polls==4&&now==80001);reset(2,510);run();assert(starts>=20&&!strcmp(rtt_service.state,"error"));for(int i=1;i<starts&&i<32;i++)assert(start_times[i]-start_times[i-1]>=500000);reset(3,10);found=true;rtt_service.period=1000000;run();assert(events>=4&&stream_counter>=4);reset(4,5);running=false;rtt_service.wait_running=true;run();assert(starts==1);reset(5,4);found=true;run();assert(published==0);reset(6,6);flashing=true;running=false;run();assert(starts==1&&waits==6);reset(7,5);epoch=2;running=false;run();assert(starts==1&&rtt_service.epoch==2);reset(8,5);rtt_service.fixed_cb=0x20000000;run();assert(starts==0&&polls==0&&rtt_service.fixed_cb==0x20000000);puts("production RTT lifecycle tests passed");}
'''
with tempfile.TemporaryDirectory() as tmp:
 p=pathlib.Path(tmp);(p/'test.c').write_text(pre+function+post,encoding='utf-8');compiler=os.environ.get('CC') or shutil.which('cc') or shutil.which('gcc') or 'cc';subprocess.run([compiler,'-std=gnu11','-Wall','-Wextra','-Werror',str(p/'test.c'),'-o',str(p/'test.exe')],check=True);subprocess.run([str(p/'test.exe')],check=True)

