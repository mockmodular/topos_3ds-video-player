//Includes.
#include "text_cache.h"
#include "font_bank.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

//Defines.
//Hash table slots, must be a power of 2.
#define TEXT_CACHE_SLOTS			(uint32_t)(256)
//Keep the table at most ~60% full so probing stays short.
#define TEXT_CACHE_MAX_ENTRIES		(uint32_t)(160)
//Storage for the cached strings (NUL terminated copies).
#define TEXT_CACHE_ARENA_SIZE		(uint32_t)(8192)
//Longer strings are not cached (callers use their uncached path).
#define TEXT_CACHE_MAX_STR_LEN		(size_t)(1023)

//Typedefs.
typedef struct
{
	bool used;
	uint16_t len;
	uint32_t hash;
	uint32_t str_offset;
	C2D_Font font;
	C2D_Text text;
} Text_cache_entry;

struct Draw_text_cache
{
	C2D_TextBuf buf;
	size_t max_glyphs;
	uint32_t num_of_entries;
	uint32_t arena_used;
	Text_cache_entry entries[TEXT_CACHE_SLOTS];
	char arena[TEXT_CACHE_ARENA_SIZE];
};

//Prototypes.
static uint32_t text_cache_hash(C2D_Font font, const char* str, size_t len);
static Text_cache_entry* text_cache_find_slot(Draw_text_cache* cache, C2D_Font font, const char* str, size_t len, uint32_t hash);

//Code.
Draw_text_cache* Draw_text_cache_create(size_t max_glyphs)
{
	Draw_text_cache* cache = NULL;

	if(max_glyphs == 0)
		return NULL;

	cache = (Draw_text_cache*)calloc(1, sizeof(Draw_text_cache));
	if(!cache)
		return NULL;

	cache->buf = C2D_TextBufNew(max_glyphs);
	if(!cache->buf)
	{
		free(cache);
		return NULL;
	}

	cache->max_glyphs = max_glyphs;
	return cache;
}

void Draw_text_cache_destroy(Draw_text_cache* cache)
{
	if(!cache)
		return;

	if(cache->buf)
		C2D_TextBufDelete(cache->buf);

	free(cache);
}

void Draw_text_cache_clear(Draw_text_cache* cache)
{
	if(!cache)
		return;

	C2D_TextBufClear(cache->buf);
	for(uint32_t i = 0; i < TEXT_CACHE_SLOTS; i++)
		cache->entries[i].used = false;

	cache->num_of_entries = 0;
	cache->arena_used = 0;
}

bool Draw_text_cache_get(Draw_text_cache* cache, C2D_Font font, const char* str, size_t len, C2D_Text* out_text)
{
	uint32_t hash = 0;
	Text_cache_entry* entry = NULL;
	const char* parse_end = NULL;
	char* copy = NULL;
	C2D_Text text = { 0, };

	if(!cache || !str || !out_text || len == 0)
		return false;

	//Too long to cache, or it contains a NUL inside the range (would be cut by the parser).
	//Each byte produces at most one glyph, so len is an upper bound of the glyphs needed.
	if(len > TEXT_CACHE_MAX_STR_LEN || len > cache->max_glyphs || memchr(str, '\0', len))
		return false;

	hash = text_cache_hash(font, str, len);
	entry = text_cache_find_slot(cache, font, str, len, hash);
	if(entry && entry->used)
	{
		//Hit: exact string match (not only the hash).
		*out_text = entry->text;
		return true;
	}

	//Miss: make sure there is room for the entry, the string copy and the glyphs; otherwise start over.
	if(!entry || cache->num_of_entries >= TEXT_CACHE_MAX_ENTRIES
	|| (cache->arena_used + len + 1) > TEXT_CACHE_ARENA_SIZE
	|| (C2D_TextBufGetNumGlyphs(cache->buf) + len) > cache->max_glyphs)
	{
		Draw_text_cache_clear(cache);
		entry = text_cache_find_slot(cache, font, str, len, hash);
		if(!entry)
			return false;
	}

	copy = &cache->arena[cache->arena_used];
	memcpy(copy, str, len);
	copy[len] = '\0';

	Sarasa_prepare(font, copy, len);
	parse_end = C2D_TextFontParse(&text, font, cache->buf, copy);
	if(!parse_end || *parse_end != '\0')
	{
		//Failed or did not fit (should not happen after the room check). Drop everything so the
		//buffer has no half parsed glyphs, and let the caller use its own path.
		Draw_text_cache_clear(cache);
		return false;
	}

	C2D_TextOptimize(&text);

	entry->used = true;
	entry->len = (uint16_t)len;
	entry->hash = hash;
	entry->str_offset = cache->arena_used;
	entry->font = font;
	entry->text = text;

	cache->arena_used += (uint32_t)(len + 1);
	cache->num_of_entries++;

	*out_text = text;
	return true;
}

static uint32_t text_cache_hash(C2D_Font font, const char* str, size_t len)
{
	//FNV-1a 32bit.
	uint32_t hash = 2166136261u ^ (uint32_t)((uintptr_t)font >> 3);

	for(size_t i = 0; i < len; i++)
	{
		hash ^= (uint8_t)str[i];
		hash *= 16777619u;
	}

	return hash;
}

//Returns the slot holding str (used == true), or the empty slot where it should be inserted (used == false),
//or NULL if the table is full (can not happen while num_of_entries < TEXT_CACHE_SLOTS).
static Text_cache_entry* text_cache_find_slot(Draw_text_cache* cache, C2D_Font font, const char* str, size_t len, uint32_t hash)
{
	uint32_t index = (hash & (TEXT_CACHE_SLOTS - 1));

	for(uint32_t i = 0; i < TEXT_CACHE_SLOTS; i++)
	{
		Text_cache_entry* entry = &cache->entries[index];

		if(!entry->used)
			return entry;

		if(entry->hash == hash && entry->font == font && entry->len == len && memcmp(&cache->arena[entry->str_offset], str, len) == 0)
			return entry;

		index = ((index + 1) & (TEXT_CACHE_SLOTS - 1));
	}

	return NULL;
}
