#include "magiclink_debug.h"
extern void gdb_net_task(void *);
void (*volatile link_gdb_port)(void *) = gdb_net_task;
esp_err_t (*volatile link_debug_init)(void) = magiclink_debug_init;
/* Link only: never initialize hardware in this test app. */
void app_main(void) { if (!link_gdb_port || !link_debug_init) __builtin_trap(); }
