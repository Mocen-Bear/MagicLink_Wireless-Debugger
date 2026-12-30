#pragma once
#include "general.h"
#define RTT_UP_BUF_SIZE 72
uint32_t rtt_write(uint32_t, const char *, uint32_t);
int32_t rtt_getchar(uint32_t);
bool rtt_nodata(uint32_t);
