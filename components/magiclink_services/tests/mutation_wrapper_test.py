import os, pathlib, shutil, subprocess, tempfile
root=pathlib.Path(__file__).resolve().parents[3]
src=(root/'components/magiclink_services/magiclink_services.c').read_text(encoding='utf-8')
def function(signature):
 start=src.index(signature); opening=src.index('{',start); depth=1; i=opening+1
 while depth:
  if src[i]=='{': depth+=1
  elif src[i]=='}': depth-=1
  i+=1
 return src[start:i]
names=['static esp_err_t json_reply(', 'static esp_err_t error(', 'static cJSON *read_json(', 'static const char *http_status(', 'static bool request_digest(', 'static esp_err_t mutation(']
pre=r'''
#include <stdint.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <assert.h>
#include "cJSON.h"
#include "magiclink_dedup.h"
#define MAX_BODY 4096
#define REQUEST_CONTEXT_MAGIC 0x4d4c5251u
#define ESP_OK 0
#define ESP_ERR_NO_MEM -1
#define HTTPD_RESP_USE_STRLEN -1
#define PSA_SUCCESS 0
#define PSA_ALG_SHA_256 1
#define PSA_HASH_OPERATION_INIT {0}
#define portENTER_CRITICAL(x) ((void)(x))
#define portEXIT_CRITICAL(x) ((void)(x))
typedef int esp_err_t;
typedef struct { uint8_t h[32]; size_t n; } psa_hash_operation_t;
static int psa_crypto_init(void){return 0;}
static int psa_hash_setup(psa_hash_operation_t *h,int alg){(void)h;(void)alg;return 0;}
static int psa_hash_update(psa_hash_operation_t *h,const uint8_t *p,size_t n){for(size_t i=0;i<n;i++){h->h[h->n%32]=(uint8_t)(h->h[h->n%32]*33+p[i]+h->n);h->n++;}return 0;}
static int psa_hash_finish(psa_hash_operation_t *h,uint8_t *out,size_t cap,size_t *n){(void)cap;memcpy(out,h->h,32);*n=32;return 0;}
static void psa_hash_abort(psa_hash_operation_t *h){(void)h;}
static void ml_put32(uint8_t *p,uint32_t n){for(int i=0;i<4;i++)p[i]=(uint8_t)(n>>(i*8));}
typedef struct {void *user_ctx; size_t content_len; int method; const char *uri,*input,*connection,*id; size_t offset; int status; char output[1024];} httpd_req_t;
typedef struct {uint32_t magic;cJSON *body;magiclink_dedup_entry_t *entry;} request_context_t;
typedef struct {esp_err_t (*handler)(httpd_req_t *);} mutation_route_t;
static magiclink_dedup_t dedup_cache;
static int dedup_lock;
static bool authorized=true;
static bool control(httpd_req_t *r){(void)r;return authorized;}
static int64_t esp_timer_get_time(void){return 1000;}
static int httpd_req_recv(httpd_req_t *r,char *out,size_t n){memcpy(out,r->input+r->offset,n);r->offset+=n;return (int)n;}
static size_t httpd_req_get_hdr_value_len(httpd_req_t *r,const char *key){const char *s=strstr(key,"Connection")?r->connection:r->id;return s?strlen(s):0;}
static int httpd_req_get_hdr_value_str(httpd_req_t *r,const char *key,char *out,size_t cap){const char *s=strstr(key,"Connection")?r->connection:r->id;if(!s||strlen(s)>=cap)return -1;strcpy(out,s);return 0;}
static void httpd_resp_set_status(httpd_req_t *r,const char *s){r->status=atoi(s);}
static void httpd_resp_set_type(httpd_req_t *r,const char *s){(void)r;(void)s;}
static void httpd_resp_set_hdr(httpd_req_t *r,const char *k,const char *v){(void)r;(void)k;(void)v;}
static int httpd_resp_send(httpd_req_t *r,const char *s,int n){if(n<0)n=(int)strlen(s);assert(n<(int)sizeof(r->output));memcpy(r->output,s,n);r->output[n]=0;return 0;}
'''
post=r'''
static int counter;
static bool oversized;
static esp_err_t handler(httpd_req_t *r){cJSON *body=read_json(r);assert(body);cJSON_Delete(body);counter++;cJSON *out=cJSON_CreateObject();if(oversized){char big[700];memset(big,'x',sizeof(big)-1);big[sizeof(big)-1]=0;cJSON_AddStringToObject(out,"large",big);}else cJSON_AddNumberToObject(out,"counter",counter);return json_reply(r,"201 Created",out);}
static int send(const char *conn,const char *id,const char *path,const char *body,int method,char *out){mutation_route_t route={handler};httpd_req_t req={.user_ctx=&route,.content_len=body?strlen(body):0,.method=method,.uri=path,.input=body,.connection=conn,.id=id};mutation(&req);strcpy(out,req.output);return req.status;}
int main(void){char out[1024],first[1024];const char *conn="0000000000000001", *body="{\"request_id\":\"a\",\"n\":1}";magiclink_dedup_init(&dedup_cache);
 assert(send(conn,"a","/one",body,1,first)==201 && counter==1);
 assert(send(conn,"a","/one",body,1,out)==201 && counter==1 && !strcmp(first,out));
 assert(send(conn,"a","/one","{\"request_id\":\"a\",\"n\":2}",1,out)==409 && counter==1);
 assert(send(conn,"a","/two",body,1,out)==409 && counter==1);
 authorized=false;assert(send(conn,"a","/one",body,1,out)==409 && counter==1);authorized=true;
 assert(send(conn,"delete","/item",NULL,2,out)==201 && counter==2);
 assert(send(conn,"delete","/item",NULL,2,out)==201 && counter==2);
 magiclink_dedup_close(&dedup_cache,conn);
 assert(send("0000000000000002","a","/one",body,1,out)==201 && counter==3);
 oversized=true;assert(send("0000000000000002","big","/one","{\"request_id\":\"big\"}",1,first)==503 && counter==4);
 assert(send("0000000000000002","big","/one","{\"request_id\":\"big\"}",1,out)==503 && counter==4 && !strcmp(first,out));
 puts("production mutation wrapper tests passed");return 0;}
'''
with tempfile.TemporaryDirectory() as tmp:
 p=pathlib.Path(tmp); (p/'test.c').write_text(pre+'\n'.join(function(n) for n in names)+post,encoding='utf-8')
 compiler=os.environ.get('CC') or shutil.which('cc') or shutil.which('gcc') or 'cc'
 cmd=[compiler,'-std=c11','-D_POSIX_C_SOURCE=200809L','-Wall','-Wextra','-Werror','-I',str(root/'components/magiclink_services/include'),'-I',str(root/'managed_components/espressif__cjson/cJSON'),str(p/'test.c'),str(root/'components/magiclink_services/magiclink_dedup.c'),str(root/'managed_components/espressif__cjson/cJSON/cJSON.c'),'-lm','-o',str(p/'test.exe')]
 subprocess.run(cmd,check=True);subprocess.run([str(p/'test.exe')],check=True)
