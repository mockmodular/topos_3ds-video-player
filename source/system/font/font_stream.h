#pragma once
#include <stdbool.h>
#include <stdint.h>

enum { FONT_GLYPHS = 43192, FONT_RECORD_MAX = 3 + 18*18/2 };
typedef struct FontStream FontStream;

// Each stream owns a file, decoder and one decompressed block. Never shared.
FontStream *Font_stream_open(unsigned px);
void Font_stream_close(FontStream *s);
bool Font_stream_read(FontStream *s, uint16_t id, uint8_t *out);
