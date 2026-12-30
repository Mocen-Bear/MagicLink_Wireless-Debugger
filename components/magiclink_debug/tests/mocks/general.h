#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>
#define MIN(a,b) ((a)<(b)?(a):(b))
#define DEBUG_INFO(...) ((void)0)
#define gdb_out(...) ((void)0)
#define gdb_outf(...) ((void)0)

void bmp_core_lock(void);
void bmp_core_unlock(void);
