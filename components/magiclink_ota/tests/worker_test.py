"""Run the actual OTA upload worker against fault-injected HTTP/IDF adapters.
Hardware flash validation is mocked; these tests verify transaction ordering,
cleanup, and that every failure leaves the boot selection untouched.
"""
import pathlib, subprocess, tempfile
ROOT = pathlib.Path(__file__).resolve().parents[3]
source = (ROOT/'components/magiclink_ota/magiclink_ota.c').read_text(encoding='utf-8')
def function(signature):
    start = source.index(signature)
    opening = source.index('{', start)
    depth, i = 1, opening + 1
    while depth:
        depth += (source[i] == '{') - (source[i] == '}')
        i += 1
    return source[start:i]
pre = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <setjmp.h>
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_NO_MEM 1
#define ESP_ERR_TIMEOUT 2
#define ESP_ERR_INVALID_STATE 3
#define ESP_ERR_INVALID_ARG 4
#define ESP_ERR_INVALID_CRC 5
#define ESP_IMAGE_HEADER_MAGIC 0xe9
#define ESP_APP_DESC_MAGIC_WORD 0xabcd5432
#define HTTPD_SOCK_ERR_TIMEOUT -2
#define PSA_SUCCESS 0
#define PSA_ALG_SHA_256 1
#define PSA_HASH_OPERATION_INIT {0}
#define MALLOC_CAP_INTERNAL 1
#define MALLOC_CAP_8BIT 2
#define OTA_WITH_SEQUENTIAL_WRITES 0
#define BUFFER_SIZE 4096
#define PREFIX_SIZE (sizeof(esp_image_header_t)+sizeof(esp_image_segment_header_t)+sizeof(esp_app_desc_t))
#define portENTER_CRITICAL(x) ((void)0)
#define portEXIT_CRITICAL(x) ((void)0)
#define pdMS_TO_TICKS(x) (x)
typedef int esp_err_t;
typedef int esp_ota_handle_t;
typedef void *httpd_handle_t;
typedef struct { size_t content_len; void *handle; } httpd_req_t;
typedef struct { int unused; } esp_partition_t;
typedef struct { uint8_t magic; uint8_t other[23]; } esp_image_header_t;
typedef struct { uint32_t address, size; } esp_image_segment_header_t;
typedef struct { uint32_t magic_word; char project_name[32]; uint8_t app_elf_sha256[32]; } esp_app_desc_t;
typedef struct { size_t n; } psa_hash_operation_t;
typedef struct { httpd_req_t *request; uint64_t owner; const esp_partition_t *partition; uint8_t digest[32]; } upload_t;
static const char *state;
static size_t received;
static int last_error;
static unsigned char image[9000];
static size_t position, available, chunk, written, hashed;
static int begin_calls, end_calls, abort_calls, commit_calls, complete_calls, release_calls, restart_calls;
static int fail_begin, fail_write, fail_end, fail_commit, fail_alloc, bad_digest, disconnect, lost_owner, stalled, draining;
static int64_t clock_us;
static char response[256], response_status[64];
static jmp_buf returned;
static esp_app_desc_t app = {.project_name="magiclink"};
static esp_partition_t partition;
#define MAGICLINK_OWNER_WS 1
static bool magiclink_debug_operations_idle(void) { return !draining; }
static bool magiclink_debug_control_is_owner(int owner, uint64_t id) { return !lost_owner; }
static void magiclink_debug_maintenance_end(void) { release_calls++; }
static int64_t esp_timer_get_time(void) { clock_us += 1000; return clock_us; }
static void vTaskDelay(int ms) { clock_us += (int64_t)ms * 1000; }
static void vTaskDelete(void *p) { longjmp(returned, 1); }
static void esp_restart(void) { restart_calls++; longjmp(returned, 1); }
static const esp_app_desc_t *esp_app_get_description(void) { return &app; }
static void *heap_caps_malloc(size_t n, int flags) { return fail_alloc ? NULL : malloc(n); }
static int psa_crypto_init(void) { return 0; }
static int psa_hash_setup(psa_hash_operation_t *h, int a) { return 0; }
static int psa_hash_update(psa_hash_operation_t *h, const uint8_t *p, size_t n) {
  assert(!memcmp(p,image+hashed,n)); hashed += n; return 0;
}
static int psa_hash_finish(psa_hash_operation_t *h,uint8_t *out,size_t n,size_t *actual) {
  memset(out,bad_digest?1:0,32); *actual=32; return 0;
}
static void psa_hash_abort(psa_hash_operation_t *h) {}
static int httpd_req_recv(httpd_req_t *r, char *out, size_t want) {
  if(stalled){clock_us+=1000000;return HTTPD_SOCK_ERR_TIMEOUT;}
  if(position>=available) return disconnect ? -1 : 0;
  size_t n=want<chunk?want:chunk; if(n>available-position)n=available-position;
  memcpy(out,image+position,n);position+=n;return n;
}
static int esp_ota_begin(const esp_partition_t *p,size_t n,esp_ota_handle_t *h) {
  begin_calls++; *h=1; return fail_begin ? ESP_FAIL : ESP_OK;
}
static int esp_ota_write(esp_ota_handle_t h,const void *p,size_t n) {
  assert(!memcmp(p,image+written,n)); written+=n; return fail_write ? ESP_FAIL : ESP_OK;
}
static int esp_ota_end(esp_ota_handle_t h) { end_calls++; return fail_end?ESP_FAIL:ESP_OK; }
static int esp_ota_abort(esp_ota_handle_t h) { abort_calls++; return 0; }
static int esp_ota_set_boot_partition(const esp_partition_t *p) {
  assert(end_calls==1 && !fail_end && written==sizeof(image) && hashed==sizeof(image));
  commit_calls++; return fail_commit?ESP_FAIL:ESP_OK;
}
static const char *esp_err_to_name(int e) {return e==0?"ESP_OK":"failure";}
static void httpd_resp_set_status(httpd_req_t *r,const char *s) {strcpy(response_status,s);}
static void httpd_resp_set_type(httpd_req_t *r,const char *s) {}
static void httpd_resp_set_hdr(httpd_req_t *r,const char *k,const char *v) {}
static int httpd_resp_sendstr(httpd_req_t *r,const char *s) {strcpy(response,s);return 0;}
static int httpd_req_to_sockfd(httpd_req_t *r) {return 1;}
static void httpd_req_async_handler_complete(httpd_req_t *r) {complete_calls++;}
static void httpd_sess_trigger_close(void *s,int fd) {}
'''
post = r'''
static void run(int scenario) {
 position=written=hashed=received=0;available=sizeof(image);chunk=7;clock_us=0;
 begin_calls=end_calls=abort_calls=commit_calls=complete_calls=release_calls=restart_calls=0;
 fail_begin=fail_write=fail_end=fail_commit=fail_alloc=bad_digest=disconnect=lost_owner=stalled=draining=0;
 memset(image,0,sizeof(image));image[0]=ESP_IMAGE_HEADER_MAGIC;
 esp_app_desc_t incoming=app;incoming.magic_word=ESP_APP_DESC_MAGIC_WORD;
 memcpy(image+sizeof(esp_image_header_t)+sizeof(esp_image_segment_header_t),&incoming,sizeof(incoming));
 for(size_t i=PREFIX_SIZE;i<sizeof(image);i++)image[i]=(uint8_t)i;
 if(scenario==1){available=500;disconnect=1;}
 if(scenario==2)bad_digest=1;
 if(scenario==3)fail_write=1;
 if(scenario==4)fail_end=1;
 if(scenario==5)fail_commit=1;
 if(scenario==6)image[0]=0;
 if(scenario==7)image[sizeof(esp_image_header_t)+sizeof(esp_image_segment_header_t)+offsetof(esp_app_desc_t,project_name)]='X';
 if(scenario==8)lost_owner=1;
 if(scenario==9)stalled=1;
 if(scenario==10)fail_alloc=1;
 if(scenario==11)draining=1;
 if(scenario==12)fail_begin=1;
 if(scenario==13)available=20;
 if(scenario==14)chunk=4096;
 httpd_req_t request={.content_len=sizeof(image)};
 upload_t *job=calloc(1,sizeof(*job));job->request=&request;job->owner=1;job->partition=&partition;
 if(!setjmp(returned)) upload_worker(job);
 assert(complete_calls==1);
 if(scenario==0||scenario==14){
  assert(commit_calls==1&&restart_calls==1&&release_calls==0&&abort_calls==0);
  assert(!strcmp(response_status,"200 OK"));
 }else{
  assert(restart_calls==0&&release_calls==1);
  assert(commit_calls==(scenario==5));
  assert(!strcmp(response_status,"422 Unprocessable Entity"));
  if(scenario==1||scenario==2||scenario==3)assert(abort_calls==1);
  if(scenario==4)assert(abort_calls==0);
 }
}
int main(void){for(int i=0;i<15;i++)run(i);puts("OTA worker: 15 success/fault scenarios passed");}
'''
with tempfile.TemporaryDirectory(prefix='magiclink-ota-test-') as tmp:
    c=pathlib.Path(tmp)/'worker.c'; exe=pathlib.Path(tmp)/'worker.exe'
    c.write_text(pre+'\n'+ '\n'.join(function(x) for x in ['static void hex(', 'static esp_err_t reply(', 'static void update_state(', 'static void upload_worker('])+post,encoding='utf-8')
    subprocess.run(['gcc','-std=c11','-Wall','-Wextra','-Werror','-Wno-unused-parameter',str(c),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
