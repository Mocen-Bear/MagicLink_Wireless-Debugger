#pragma once
#include "general.h"
typedef uint32_t target_addr_t;
typedef struct target_ram { uint32_t start, length; struct target_ram *next; } target_ram_s;
typedef struct target { target_ram_s *ram; bool flash_mode; } target_s;
uint32_t target_mem32_read(target_s *, void *, uint32_t, size_t);
uint32_t target_mem32_write(target_s *, uint32_t, const void *, size_t);
