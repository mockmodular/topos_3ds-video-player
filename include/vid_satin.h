#pragma once

#include <stdint.h>

/* Numerals of the cloth skin (data: scripts/gen_satin.py). Draw them 1:1 on whole pixels. */
#define VID_SATIN_CHARS  "0123456789:"
#define VID_SATIN_COUNT  (sizeof(VID_SATIN_CHARS) - 1)
#define VID_SATIN_TEX_W  256
#define VID_SATIN_TEX_H  64
#define VID_SATIN_CAP    30

typedef struct {
    uint8_t x, y, w;
    int8_t  off_x;
    uint8_t advance;
} VidSatin;

extern const VidSatin vid_satin[VID_SATIN_COUNT];
extern const uint8_t vid_satin_tex[VID_SATIN_TEX_W * VID_SATIN_TEX_H];
