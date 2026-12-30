"""Exercise production target_execution and session_free observer bookkeeping on the host."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[3]
source = (root / 'components/magiclink_services/magiclink_services.c').read_text(encoding='utf-8')


def extract(marker: str) -> str:
    start = source.index(marker)
    opening = source.index('{', start)
    depth, end = 1, opening + 1
    while depth:
        depth += (source[end] == '{') - (source[end] == '}')
        end += 1
    return source[start:end]


prelude = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef int esp_err_t;
typedef int portMUX_TYPE;
#define ESP_OK 0
#define ESP_FAIL -1
#define MAGICLINK_OWNER_WS 1
#define portENTER_CRITICAL(x) ((void)(x))
#define portEXIT_CRITICAL(x) ((void)(x))
typedef struct {
  bool backend_available;
  bool target_connected;
  int owner;
} magiclink_debug_status_t;
typedef void *TaskHandle_t;
typedef struct {
  uint64_t id;
  bool hello;
  bool observer;
  bool memory_sub;
} session_t;
typedef struct {
  bool active;
  uint64_t owner;
  uint32_t stream;
} sampler_t;
static session_t *sessions[4];
static unsigned observer_count;
static sampler_t sampler;
static int dedup_cache;
static int dedup_lock, session_lock;
static TaskHandle_t sampler_task_handle;
static bool flashing;
static int release_calls, release_owner, notify_calls, control_events;
static uint64_t release_id, control_event_id;
static int ended_events, sampler_events;
static uint32_t ended_stream, sampler_event_stream;
static char ended_reason[32], sampler_event_reason[32];
static bool execution_running;
static int running_calls;
static esp_err_t running_result;
static void magiclink_dedup_close(int *cache, const char *connection) {
  (void)cache; assert(strlen(connection) == 16);
}
static void magiclink_debug_control_release(int owner, uint64_t id) {
  release_calls++; release_owner = owner; release_id = id;
}
static void xTaskNotifyGive(TaskHandle_t task) { (void)task; notify_calls++; }
static void broadcast_control_changed(const char *state, uint64_t connection) {
  assert(!strcmp(state, "released"));
  control_events++; control_event_id = connection;
}
static void broadcast_event(const char *event, uint32_t stream, const char *reason) {
  if (!strcmp(event, "stream.ended")) {
    ended_events++; ended_stream = stream; snprintf(ended_reason, sizeof(ended_reason), "%s", reason);
  } else {
    assert(!strcmp(event, "sampler.state"));
    sampler_events++; sampler_event_stream = stream; snprintf(sampler_event_reason, sizeof(sampler_event_reason), "%s", reason);
  }
}
static bool flash_active(void) { return flashing; }
static esp_err_t magiclink_debug_running(bool *running) {
  running_calls++;
  if (running_result != ESP_OK) return running_result;
  *running = execution_running;
  return ESP_OK;
}
'''

target_execution = extract('static const char *target_execution(magiclink_debug_status_t debug)')
session_free = extract('static void session_free(void *p)')

tests = r'''
static void reset_events(void) {
  ended_events = sampler_events = 0; ended_stream = sampler_event_stream = 0;
  ended_reason[0] = sampler_event_reason[0] = 0;
}
static void check_execution(void) {
  magiclink_debug_status_t debug = {.backend_available=false, .target_connected=true, .owner=MAGICLINK_OWNER_WS};
  running_calls = 0;
  assert(!strcmp(target_execution(debug), "unavailable") && running_calls == 0);

  debug.backend_available = true; debug.target_connected = false;
  assert(!strcmp(target_execution(debug), "disconnected") && running_calls == 0);

  debug.target_connected = true;
  debug.owner = 2; /* GDB-owned target: never poll it through the service executor. */
  assert(!strcmp(target_execution(debug), "unknown") && running_calls == 0);
  debug.owner = 0; /* Detached target is also conservative. */
  assert(!strcmp(target_execution(debug), "unknown") && running_calls == 0);

  debug.owner = MAGICLINK_OWNER_WS; flashing = true; /* maintenance or an active flash job */
  assert(!strcmp(target_execution(debug), "unknown") && running_calls == 0);
  flashing = false;

  execution_running = true; running_result = ESP_OK;
  assert(!strcmp(target_execution(debug), "running") && running_calls == 1);
  execution_running = false;
  assert(!strcmp(target_execution(debug), "halted") && running_calls == 2);
  running_result = ESP_FAIL;
  assert(!strcmp(target_execution(debug), "unknown") && running_calls == 3);
  running_result = ESP_OK;
}
int main(void) {
  check_execution();

  session_t *control = calloc(1, sizeof(*control));
  session_t *observer_a = calloc(1, sizeof(*observer_a));
  session_t *observer_b = calloc(1, sizeof(*observer_b));
  session_t *pre_hello = calloc(1, sizeof(*pre_hello));
  assert(control && observer_a && observer_b && pre_hello);
  control->id = 1; control->hello = true;
  observer_a->id = 0x11; observer_a->hello = true; observer_a->observer = true; observer_a->memory_sub = true;
  observer_b->id = 0x12; observer_b->hello = true; observer_b->observer = true; observer_b->memory_sub = true;
  pre_hello->id = 3; /* not admitted yet: must not affect control or observer count */
  sessions[0] = control; sessions[1] = observer_a; sessions[2] = observer_b; sessions[3] = pre_hello;
  observer_count = 2; sampler.active = true; sampler.owner = control->id; sampler.stream = 9;
  sampler_task_handle = (TaskHandle_t)1; reset_events();

  /* Controller leaves: only its own slot, sampler and control ownership go away. */
  session_free(control);
  assert(sessions[0] == NULL && sessions[1] == observer_a && sessions[2] == observer_b && sessions[3] == pre_hello);
  assert(observer_count == 2 && !sampler.active);
  assert(!observer_a->memory_sub && !observer_b->memory_sub);
  assert(ended_events == 1 && ended_stream == 9 && !strcmp(ended_reason, "control_lost"));
  assert(sampler_events == 1 && sampler_event_stream == 9 && !strcmp(sampler_event_reason, "stopped"));
  assert(release_calls == 1 && release_owner == MAGICLINK_OWNER_WS && release_id == 1);
  assert(notify_calls == 1 && control_events == 1 && control_event_id == 1);

  /* An observer leaving decrements its seat exactly once but cannot release control, touch the sampler or emit control events. */
  reset_events();
  session_free(observer_a);
  assert(sessions[1] == NULL && sessions[2] == observer_b && observer_count == 1);
  assert(!sampler.active && release_calls == 1 && notify_calls == 1 && control_events == 1);
  assert(ended_events == 0 && sampler_events == 0);

  /* A new controller and sampler are independent of the remaining observer. */
  session_t *control2 = calloc(1, sizeof(*control2));
  assert(control2);
  control2->id = 2; control2->hello = true;
  sessions[0] = control2; sampler.active = true; sampler.owner = 2; sampler.stream = 10;
  observer_b->memory_sub = true;
  session_free(observer_b);
  assert(sessions[2] == NULL && observer_count == 0);
  assert(sampler.active && sampler.owner == 2 && release_calls == 1 && notify_calls == 1 && control_events == 1);
  assert(observer_b->memory_sub && ended_events == 0 && sampler_events == 0);

  /* A socket that never completed hello is not counted as an observer and does not release another owner's control. */
  session_free(pre_hello);
  assert(sessions[0] == control2 && sessions[3] == NULL && observer_count == 0);
  assert(sampler.active && release_calls == 1 && notify_calls == 1 && control_events == 1);

  session_free(control2);
  assert(sessions[0] == NULL && !sampler.active && observer_count == 0);
  assert(release_calls == 2 && release_id == 2 && notify_calls == 2 && control_events == 2);
  assert(ended_events == 1 && ended_stream == 10 && !strcmp(ended_reason, "control_lost"));
  assert(sampler_events == 1 && sampler_event_stream == 10 && !strcmp(sampler_event_reason, "stopped"));
  session_free(NULL); /* defensive no-op */
  puts("Observer lifecycle and target_execution gating tests passed");
  return 0;
}
'''

with tempfile.TemporaryDirectory(prefix='magiclink-observer-') as directory:
    folder = Path(directory)
    test = folder / 'test.c'
    test.write_text(prelude + '\n' + target_execution + '\n' + session_free + '\n' + tests, encoding='utf-8')
    exe = folder / 'test.exe'
    subprocess.run(['gcc', '-std=c11', '-Wall', '-Wextra', '-Werror', str(test), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
