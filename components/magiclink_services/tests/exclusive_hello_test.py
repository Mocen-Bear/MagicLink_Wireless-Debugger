"""Exercise the production hello admission block with real cJSON on the host."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[3]
source = (root / 'components/magiclink_services/magiclink_services.c').read_text(encoding='utf-8')
start = source.index('  if (!s->hello) {')
opening = source.index('{', start)
depth, end = 1, opening + 1
while depth:
    depth += (source[end] == '{') - (source[end] == '}')
    end += 1
block = source[start:end]
cjson = root / 'managed_components/espressif__cjson/cJSON'
prelude = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include "cJSON.h"
typedef int esp_err_t;
typedef int httpd_req_t;
 typedef struct { bool hello; bool observer; uint64_t id; } session_t;
 #define ESP_OK 0
 #define MAGICLINK_OWNER_WS 1
 #define MAX_WS_OBSERVERS 3
 #define portENTER_CRITICAL(x) ((void)(x))
 #define portEXIT_CRITICAL(x) ((void)(x))
 static int session_lock;
 static unsigned observer_count;
static uint64_t owner;
static bool flashing;
static const char *failure;
static cJSON *response;
static bool flash_active(void) { return flashing; }
static int magiclink_debug_control_acquire(int kind, uint64_t id) {
  assert(kind == MAGICLINK_OWNER_WS);
  if (owner) return -1;
  owner = id; return ESP_OK;
}
static int ws_fail(httpd_req_t *req, const char *code, bool close) {
  (void)req; assert(close); failure = code; return -1;
}
static int ws_send(httpd_req_t *req, cJSON *out) {
  (void)req; response=out; return ESP_OK;
}
static void broadcast_control_changed(const char *state, uint64_t connection) {
  (void)state; (void)connection;
}
static int hello(session_t *s, const char *text) {
  httpd_req_t *req = NULL;
  cJSON *body=cJSON_Parse(text);
  cJSON *op=cJSON_GetObjectItemCaseSensitive(body,"op");
'''
tests = r'''
  cJSON_Delete(body); return -2;
}
 int main(void) {
   session_t first={.id=1}, second={.id=2}, third={.id=3};
   session_t ob1={.id=11}, ob2={.id=12}, ob3={.id=13}, ob4={.id=14};
   assert(hello(&first,"{\"op\":\"hello\",\"version\":1}")==0);
   assert(first.hello && owner==1);
   assert(!cJSON_GetObjectItemCaseSensitive(response,"mode"));
   assert(!strcmp(cJSON_GetObjectItemCaseSensitive(response,"role")->valuestring,"control"));
   assert(!strcmp(cJSON_GetObjectItemCaseSensitive(response,"connection_id")->valuestring,"0000000000000001"));
   cJSON_Delete(response);
   assert(hello(&ob1,"{\"op\":\"hello\",\"version\":1,\"role\":\"observer\"}")==0);
   assert(ob1.hello && ob1.observer && owner==1 && observer_count==1);
   assert(!strcmp(cJSON_GetObjectItemCaseSensitive(response,"role")->valuestring,"observer"));
   assert(!strcmp(cJSON_GetObjectItemCaseSensitive(response,"connection_id")->valuestring,"000000000000000b"));
   cJSON_Delete(response);
   assert(hello(&ob2,"{\"op\":\"hello\",\"version\":1,\"role\":\"observer\"}")==0 && observer_count==2);
   cJSON_Delete(response);
   assert(hello(&ob3,"{\"op\":\"hello\",\"version\":1,\"role\":\"observer\"}")==0 && observer_count==3);
   cJSON_Delete(response);
   assert(hello(&ob4,"{\"op\":\"hello\",\"version\":1,\"role\":\"observer\"}")==-1);
   assert(!strcmp(failure,"connection_busy") && !ob4.hello && owner==1 && observer_count==3);
   assert(hello(&second,"{\"op\":\"hello\",\"version\":1}")==-1);
   assert(!strcmp(failure,"connection_busy") && !second.hello && owner==1);
   owner=0; /* Owner release itself is covered by maintenance_test.py. */
   assert(hello(&second,"{\"op\":\"hello\",\"version\":1,\"role\":\"control\"}")==0);
   assert(owner==2); cJSON_Delete(response);
   observer_count=0; /* Simulate the three observers leaving; session_free decrements in firmware. */
   owner=99; /* An existing GDB owner uses the same admission gate. */
   assert(hello(&third,"{\"op\":\"hello\",\"version\":1}")==-1);
   assert(!strcmp(failure,"connection_busy") && owner==99);
   flashing=true; /* Observers may join while GDB owns the probe or a flash owns maintenance. */
   assert(hello(&ob4,"{\"op\":\"hello\",\"version\":1,\"role\":\"observer\"}")==0);
   assert(ob4.hello && ob4.observer && owner==99 && observer_count==1);
   assert(!strcmp(cJSON_GetObjectItemCaseSensitive(response,"role")->valuestring,"observer"));
   cJSON_Delete(response);
   observer_count=0;
   owner=0; flashing=true;
   assert(hello(&third,"{\"op\":\"hello\",\"version\":1}")==-1 && owner==0);
   flashing=false;
   assert(hello(&third,"{\"op\":\"hello\",\"version\":2}")==-1);
   assert(!strcmp(failure,"invalid_hello"));
   assert(hello(&third,"{\"op\":\"hello\",\"version\":1,\"role\":\"admin\"}")==-1);
   assert(!strcmp(failure,"invalid_hello"));
   puts("Hello roles: default controller, three observers, busy, GDB/flash admission and version validation passed");
}
'''
with tempfile.TemporaryDirectory(prefix='magiclink-exclusive-') as directory:
    folder = Path(directory)
    test = folder / 'test.c'
    test.write_text(prelude + block + tests, encoding='utf-8')
    exe = folder / 'test.exe'
    subprocess.run(['gcc', '-std=c11', '-Wall', '-Wextra', '-Werror', '-I'+str(cjson), str(test), str(cjson/'cJSON.c'), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
