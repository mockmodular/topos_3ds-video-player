#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "font_stream.h"

enum { FONT_BATCH = 64 };
void Font_reader_request(unsigned px, const uint16_t *ids, unsigned count);
bool Font_reader_take(unsigned px, uint16_t id, uint8_t *out);
void Font_reader_stop(void);
