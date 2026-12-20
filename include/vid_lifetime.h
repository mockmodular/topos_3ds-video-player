#pragma once
#include <stdbool.h>
#include <stdint.h>

// The low byte holds a queue opcode. Upper bits identify the owner of delayed
// work. Zero is reserved for lifecycle/barrier messages that must always run.
void Vid_begin_session(void);
void Vid_begin_seek(void);
uint32_t Vid_session_id(void);
uint32_t Vid_seek_id(void);

static inline uint32_t Vid_tag(uint32_t id, uint32_t opcode)
{
    return id | opcode;
}

static inline bool Vid_receive(uint32_t message, uint32_t current, uint32_t *opcode)
{
    uint32_t id = message & ~255u;
    if(id && current != id) return false;
    *opcode = message & 255u;
    return true;
}
