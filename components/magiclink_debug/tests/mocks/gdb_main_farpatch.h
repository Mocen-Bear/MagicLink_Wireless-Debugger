#pragma once
#include <stdint.h>
#include <stdbool.h>
#define EXCEPTION_TLS_INDEX 2
#define GDB_TLS_INDEX 1
struct gdb_wifi_instance { uint32_t magic; int sock; bool is_shutting_down; };
