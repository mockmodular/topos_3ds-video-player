#include "subtitle_text.h"
#include "gbk_table.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>

void Sub_language(char dst[SUB_LANGUAGE_CAP], const char *src)
{
    size_t n = 0;
    for (; src && *src && n < SUB_LANGUAGE_CAP - 1; ++src) {
        char c = *src;
        if (c >= 'A' && c <= 'Z') c = (char)(c + ('a' - 'A'));
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) dst[n++] = c;
    }
    dst[n] = 0;
    if (!n) strcpy(dst, "und");
}

int Sub_wrap(const char *header)
{
    const char *p = header ? strstr(header, "WrapStyle:") : NULL;
    return p && strtol(p + 10, NULL, 10) == 2 ? 2 : 0;
}

static bool html_tag(const char *p, const char *end)
{
    if (*p == '/') ++p;
    size_t n = (size_t)(end - p);
    return (n == 1 && strchr("iIbBuUsS", *p)) ||
        (n >= 4 && !strncasecmp(p, "font", 4) && (n == 4 || p[4] == ' ')) ||
        (n >= 4 && !strncasecmp(p, "span", 4) && (n == 4 || p[4] == ' '));
}

/* Copy complete UTF-8 scalars only. In particular a malformed/truncated
 * input should never make the font decoder read beyond the string. */
static size_t scalar_len(const unsigned char *s)
{
    if (*s < 128) return 1;
    if (*s < 194 || *s > 244) return 0;
    size_t n = *s < 224 ? 2 : (*s < 240 ? 3 : 4);
    for (size_t i = 1; i < n; ++i) if ((s[i] & 192) != 128) return 0;
    if ((*s == 224 && s[1] < 160) || (*s == 237 && s[1] >= 160) ||
        (*s == 240 && s[1] < 144) || (*s == 244 && s[1] >= 144)) return 0;
    return n;
}

bool Sub_plain(char dst[SUB_TEXT_CAP], const char *src, bool ass, int wrap)
{
    size_t n = 0;
    bool drawing = false;
    const char *p = src;
    while (*p && n < SUB_TEXT_CAP - 1) {
        const char *end;
        if (*p == '{' && (ass || p[1] == '\\') && (end = strchr(p + 1, '}'))) {
            for (++p; p < end; ++p) {
                if (*p != '\\') continue;
                if (p[1] == 'p' && isdigit((unsigned char)p[2]))
                    drawing = strtoul(p + 2, NULL, 10) != 0;
                if (p[1] == 'q' && p[2] >= '0' && p[2] <= '3') wrap = p[2] - '0';
            }
            p = end + 1;
            continue;
        }
        if (drawing || *p == '\r') { ++p; continue; }
        if (ass && *p == '\\' && (p[1] == 'N' || p[1] == 'n' || p[1] == 'h')) {
            dst[n++] = p[1] == 'N' || (p[1] == 'n' && wrap == 2) ? '\n' : ' ';
            p += 2;
            continue;
        }
        if (!ass && *p == '<' && (end = strchr(p + 1, '>'))) {
            if (html_tag(p + 1, end)) { p = end + 1; continue; }
            if (!strncasecmp(p, "<br>", 4) || !strncasecmp(p, "<br/>", 5)) {
                dst[n++] = '\n'; p = end + 1; continue;
            }
        }
        if (!ass && *p == '&') {
            if (!strncmp(p, "&amp;", 5)) { dst[n++] = '&'; p += 5; continue; }
            if (!strncmp(p, "&lt;", 4)) { dst[n++] = '<'; p += 4; continue; }
            if (!strncmp(p, "&gt;", 4)) { dst[n++] = '>'; p += 4; continue; }
        }
        size_t len = scalar_len((const unsigned char *)p);
        if (!len) { ++p; continue; }
        if (n + len >= SUB_TEXT_CAP) break;
        memcpy(dst + n, p, len);
        n += len;
        p += len;
    }
    while (n && isspace((unsigned char)dst[n - 1])) --n;
    dst[n] = 0;
    return n != 0;
}

/* Matroska: ReadOrder,Layer,Style,Name,MarginL,MarginR,MarginV,Effect,Text.
 * Never split inside Text (both commas and empty fields are significant). */
bool Sub_packet_text(char dst[SUB_TEXT_CAP], const char *src, bool ass, int wrap, uint32_t *order)
{
    if (ass) {
        *order = (uint32_t)strtoul(src, NULL, 10);
        for (int i = 0; i < 8; ++i) {
            src = strchr(src, ',');
            if (!src) return false;
            ++src;
        }
    }
    return Sub_plain(dst, src, ass, wrap);
}

static int64_t timestamp(const char *s)
{
    int h, m, sec, used = 0;
    if (sscanf(s, " %3d:%2d:%2d%n", &h, &m, &sec, &used) != 3 ||
        h < 0 || m < 0 || m >= 60 || sec < 0 || sec >= 60) return -1;
    s += used;
    if (*s != '.' && *s != ',') return -1;
    ++s;
    if (!isdigit((unsigned char)*s)) return -1;
    int ms = 0;
    for (int scale = 100; scale && isdigit((unsigned char)*s); scale /= 10)
        ms += (*s++ - '0') * scale;
    return ((int64_t)h * 3600 + m * 60 + sec) * 1000 + ms;
}

static int compare(const void *aa, const void *bb)
{
    const SubCue *a = aa, *b = bb;
    if (a->start != b->start) return a->start < b->start ? -1 : 1;
    return (a->order > b->order) - (a->order < b->order);
}

void Sub_free(SubFile *file)
{
    for (size_t i = 0; i < file->count; ++i) free(file->items[i].text);
    free(file->items);
    *file = (SubFile){0};
}

/* Prefix maximum finds long cues that still span a seek even when
 * several shorter cues have already ended. */
size_t Sub_first(const SubFile *file, int64_t ms)
{
    size_t lo = 0, hi = file->count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (file->items[mid].latest_end <= ms) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

static char *trim(char *p)
{
    while (*p && isspace((unsigned char)*p)) ++p;
    size_t n = strlen(p);
    while (n && isspace((unsigned char)p[n-1])) p[--n] = 0;
    return p;
}

typedef struct { int start, end, text; } Fields;

static Fields ass_format(char *p)
{
    Fields f = {-1, -1, -1};
    for (int i = 0; p && i < 32; ++i) {
        char *next = strchr(p, ',');
        if (next) *next++ = 0;
        char *name = trim(p);
        if (!strcasecmp(name, "Start")) f.start = i;
        if (!strcasecmp(name, "End")) f.end = i;
        if (!strcasecmp(name, "Text")) f.text = i;
        p = next;
    }
    return f;
}

static char *ass_event(char *p, Fields f, SubCue *cue)
{
    cue->start = cue->end = -1;
    for (int i = 0; i < f.text; ++i) {
        char *next = strchr(p, ',');
        if (!next) return NULL;
        *next++ = 0;
        if (i == f.start) cue->start = timestamp(p);
        if (i == f.end) cue->end = timestamp(p);
        p = next;
    }
    return p;
}

/* Subtitle files are converted to UTF-8 while reading: UTF-8, UTF-16 and GBK
 * (the "ANSI" encoding of Chinese Windows) are all common. */
typedef enum { ENC_UTF8, ENC_UTF16LE, ENC_UTF16BE, ENC_GBK } Encoding;

typedef struct {
    FILE *fp;
    Encoding encoding;
    size_t pos, size;
    bool cut; /* the last line did not fit and lost its end */
    unsigned char buf[4096];
} Reader;

static int next_byte(Reader *r)
{
    if (r->pos == r->size) {
        r->size = fread(r->buf, 1, sizeof(r->buf), r->fp);
        r->pos = 0;
        if (!r->size) return EOF;
    }
    return r->buf[r->pos++];
}

static int peek_byte(Reader *r)
{
    int c = next_byte(r);
    if (c != EOF) --r->pos;
    return c;
}

static unsigned gbk_char(int lead, int trail)
{
    if (lead < 0x81 || lead > 0xfe || trail < 0x40 || trail > 0xfe || trail == 0x7f) return 0;
    return gbk_table[(lead - 0x81) * GBK_TRAILS + trail - 0x40 - (trail > 0x7f)];
}

static int next_utf16(Reader *r)
{
    int a = next_byte(r), b = a == EOF ? EOF : next_byte(r);
    if (b == EOF) return EOF;
    return r->encoding == ENC_UTF16LE ? a | b << 8 : a << 8 | b;
}

static size_t put_utf8(char out[4], unsigned c)
{
    if (c < 0x80) { out[0] = (char)c; return 1; }
    if (c < 0x800) { out[0] = (char)(0xc0 | c >> 6); out[1] = (char)(0x80 | (c & 63)); return 2; }
    if (c < 0x10000) {
        out[0] = (char)(0xe0 | c >> 12); out[1] = (char)(0x80 | (c >> 6 & 63));
        out[2] = (char)(0x80 | (c & 63)); return 3;
    }
    out[0] = (char)(0xf0 | c >> 18); out[1] = (char)(0x80 | (c >> 12 & 63));
    out[2] = (char)(0x80 | (c >> 6 & 63)); out[3] = (char)(0x80 | (c & 63));
    return 4;
}

/* Next line as UTF-8, including '\n' when there is one. False at the end of the file. */
static bool next_line(Reader *r, char *line, size_t cap)
{
    size_t n = 0;
    bool any = false;
    unsigned high = 0;
    r->cut = false;
    for (;;) {
        char utf8[4];
        size_t len = 1;
        unsigned c;
        int b = r->encoding == ENC_UTF16LE || r->encoding == ENC_UTF16BE ? next_utf16(r) : next_byte(r);
        if (b == EOF) break;
        any = true;
        c = (unsigned)b;
        if (r->encoding == ENC_UTF8) utf8[0] = (char)c;
        else if (r->encoding == ENC_GBK) {
            if (c >= 0x80) {
                /* Damaged pair: drop only the lead byte, the next one may start a new character or line. */
                c = gbk_char((int)c, peek_byte(r));
                if (!c) continue;
                next_byte(r);
            }
            len = put_utf8(utf8, c);
        } else {
            if (c >= 0xd800 && c < 0xdc00) { high = c; continue; }
            if (c >= 0xdc00 && c < 0xe000) {
                if (!high) continue;
                c = 0x10000 + ((high - 0xd800) << 10) + (c - 0xdc00);
            }
            high = 0;
            if (c == 0 || c == 0xfeff) continue;
            len = put_utf8(utf8, c);
        }
        if (n + len < cap) { memcpy(line + n, utf8, len); n += len; }
        else r->cut = true;
        if (len == 1 && utf8[0] == '\n') break;
    }
    line[n] = 0;
    return any;
}

/* A byte order mark decides. Otherwise look at the whole file: zero bytes mean UTF-16, and bytes
 * that are mostly not UTF-8 but pair up as common Chinese characters mean GBK. Other legacy
 * encodings (Latin-1, Big5) do not pair up like that and are read as UTF-8, as before. */
static Encoding detect(Reader *r)
{
    size_t total = 0, zero[2] = {0, 0}, good = 0, bad = 0, common = 0, pairs = 0;
    unsigned char s[4] = {0};
    int lead = 0;
    unsigned need = 0, have = 0;
    int c;
    while ((c = next_byte(r)) != EOF) {
        if (total < 2) s[total] = (unsigned char)c;
        if (total == 1 && s[0] == 0xff && s[1] == 0xfe) return ENC_UTF16LE;
        if (total == 1 && s[0] == 0xfe && s[1] == 0xff) return ENC_UTF16BE;
        if (!c) ++zero[total & 1];
        ++total;

        if (need && (c & 0xc0) == 0x80) {
            if (++have == need) { ++good; need = 0; }
        } else {
            if (need) ++bad;
            need = have = 0;
            if (c >= 0xc2 && c <= 0xf4) need = c < 0xe0 ? 1 : c < 0xf0 ? 2 : 3;
            else if (c >= 0x80) ++bad;
        }

        if (lead) {
            ++pairs;
            if (lead >= 0xa1 && c >= 0xa1 && gbk_char(lead, c)) ++common;
            lead = 0;
        } else if (c >= 0x80) lead = c;
    }
    if (zero[1] > total / 8 && zero[1] > zero[0]) return ENC_UTF16LE;
    if (zero[0] > total / 8) return ENC_UTF16BE;
    return bad > good && common * 4 >= pairs * 3 ? ENC_GBK : ENC_UTF8;
}

/* Bound both temporary storage and permanent index size on Old 3DS.
 * Reject oversized files atomically so another candidate can be tried. */
bool Sub_load(SubFile *file, const char *path, bool ass)
{
    FILE *fp = fopen(path, "rb");
    if (!fp) return false;
    bool ok = false, events = false;
    char *line = malloc(16384);
    char raw[SUB_TEXT_CAP], plain[SUB_TEXT_CAP];
    int wrap = 0;
    Fields fields = {1, 2, 9};
    size_t total = 0;
    int64_t end = 0;
    Reader *reader = malloc(sizeof(*reader));
    if (!line || !reader || fseek(fp, 0, SEEK_END) || ftell(fp) > 8 * 1024 * 1024 || fseek(fp, 0, SEEK_SET)) goto done;
    reader->fp = fp;
    reader->pos = reader->size = 0;
    reader->encoding = detect(reader);
    reader->pos = reader->size = 0;
    if (ferror(fp) || fseek(fp, 0, SEEK_SET)) goto done;
    while (next_line(reader, line, 16384)) {
        if (reader->cut) continue;
        char *p = trim(line);
        if (!strncmp(p, "\xef\xbb\xbf", 3)) p += 3;
        SubCue cue = {.order = (uint32_t)file->count};
        if (ass) {
            if (*p == '[') { events = !strcasecmp(p, "[Events]"); continue; }
            if (!strncasecmp(p, "WrapStyle:", 10)) wrap = strtol(p+10, NULL, 10) == 2 ? 2 : 0;
            if (!events) continue;
            if (!strncasecmp(p, "Format:", 7)) { fields = ass_format(p + 7); continue; }
            if (strncasecmp(p, "Dialogue:", 9)) continue;
            p = ass_event(p + 9, fields, &cue);
            if (!p) continue;
        } else {
            char *arrow = strstr(p, "-->");
            if (!arrow) continue;
            cue.start = timestamp(p);
            cue.end = timestamp(arrow + 3);
            size_t used = 0;
            while (next_line(reader, line, 16384)) {
                p = trim(line);
                if (!*p) break;
                if (used && used < sizeof(raw)-1) raw[used++] = '\n';
                size_t len = strlen(p);
                if (len > sizeof(raw)-1-used) len = sizeof(raw)-1-used;
                memcpy(raw+used, p, len);
                used += len;
            }
            raw[used] = 0;
            p = raw;
        }
        if (cue.start < 0 || cue.end <= cue.start || !Sub_plain(plain, p, ass, wrap)) continue;
        size_t len = strlen(plain) + 1;
        total += sizeof(cue) + len;
        if (file->count >= 16384 || total > 1536 * 1024) goto done;
        if (!(file->count % 128)) {
            SubCue *items = realloc(file->items, (file->count + 128) * sizeof(cue));
            if (!items) goto done;
            file->items = items;
        }
        cue.text = malloc(len);
        if (!cue.text) goto done;
        memcpy(cue.text, plain, len);
        file->items[file->count++] = cue;
    }
    if (ferror(fp) || !file->count) goto done;
    qsort(file->items, file->count, sizeof(SubCue), compare);
    for (size_t i = 0; i < file->count; ++i) {
        if (file->items[i].end > end) end = file->items[i].end;
        file->items[i].latest_end = end;
    }
    ok = true;
done:
    free(reader);
    free(line);
    fclose(fp);
    if (!ok) Sub_free(file);
    return ok;
}
