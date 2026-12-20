#pragma once

#include <stdint.h>

/* Large numerals, play ">" and pause "|", and the letters of "topos" (data: scripts/gen_numerals.py). */
#define VID_NUMERAL_CHARS  "0123456789:+-tops>|"
#define VID_NUMERAL_COUNT  (sizeof(VID_NUMERAL_CHARS) - 1)
#define VID_NUMERAL_TEX_W  512
#define VID_NUMERAL_TEX_H  128
#define VID_NUMERAL_CAP    44   /* height of the digits at full size */

typedef struct {
    uint16_t x;
    uint8_t  y, w, h;
    int8_t   off_x, off_y;
    uint8_t  advance;
} VidNumeral;

extern const VidNumeral vid_numerals[VID_NUMERAL_COUNT];
extern const uint8_t vid_numerals_tex[VID_NUMERAL_TEX_W * VID_NUMERAL_TEX_H];
