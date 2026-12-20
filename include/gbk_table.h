#pragma once
#include <stdint.h>

#define GBK_LEADS  126
#define GBK_TRAILS 190

extern const uint16_t gbk_table[GBK_LEADS * GBK_TRAILS];
