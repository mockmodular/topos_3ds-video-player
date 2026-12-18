#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define SUB_TEXT_CAP 1024
#define SUB_LANGUAGE_CAP 9

typedef struct {
    int64_t start, end;
    uint32_t order;
    char *text;
    int64_t latest_end;
} SubCue;

typedef struct {
    SubCue *items;
    size_t count;
} SubFile;

void Sub_language(char dst[SUB_LANGUAGE_CAP], const char *src);
bool Sub_plain(char dst[SUB_TEXT_CAP], const char *src, bool ass, int wrap);
bool Sub_packet_text(char dst[SUB_TEXT_CAP], const char *src, bool ass, int wrap, uint32_t *order);
int Sub_wrap(const char *header);
bool Sub_load(SubFile *file, const char *path, bool ass);
void Sub_free(SubFile *file);
size_t Sub_first(const SubFile *file, int64_t ms);
