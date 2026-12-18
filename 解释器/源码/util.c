#include "iris.h"

#include <ctype.h>
#include <errno.h>
#include <locale.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wctype.h>

/* ------------------------------------------------------------------ */
/* Arena                                                               */
/* ------------------------------------------------------------------ */

struct ArenaBlock {
    ArenaBlock *next;
    size_t used;
    size_t cap;
    unsigned char data[];
};

static size_t align16(size_t n) { return (n + 15u) & ~(size_t)15u; }

Arena *arena_new(void) {
    Arena *a = (Arena *)calloc(1, sizeof(Arena));
    if (!a) {
        fputs("Iris: sem memória\n", stderr);
        exit(1);
    }
    return a;
}

void arena_free(Arena *a) {
    if (!a) return;
    ArenaBlock *b = a->head;
    while (b) {
        ArenaBlock *next = b->next;
        free(b);
        b = next;
    }
    free(a);
}

void *arena_alloc(Arena *a, size_t size) {
    if (!a) return NULL;
    if (size == 0) size = 1;
    if (size > (size_t)-1 - sizeof(ArenaBlock) - 16) return NULL;
    size = align16(size);
    ArenaBlock *b = a->head;
    if (!b || b->cap - b->used < size) {
        size_t cap = size > 16384 ? size : 16384;
        b = (ArenaBlock *)malloc(sizeof(ArenaBlock) + cap);
        if (!b) {
            fputs("Iris: sem memória\n", stderr);
            exit(1);
        }
        b->next = a->head;
        b->used = 0;
        b->cap = cap;
        a->head = b;
    }
    void *p = b->data + b->used;
    b->used += size;
    return p;
}

void *arena_calloc(Arena *a, size_t count, size_t size) {
    if (count && size > (size_t)-1 / count) return NULL;
    size_t total = count * size;
    void *p = arena_alloc(a, total);
    if (p) memset(p, 0, total);
    return p;
}

char *arena_strndup(Arena *a, const char *s, size_t n) {
    char *p = (char *)arena_alloc(a, n + 1);
    if (!p) return NULL;
    memcpy(p, s, n);
    p[n] = '\0';
    return p;
}

char *arena_strdup(Arena *a, const char *s) {
    if (!s) s = "";
    return arena_strndup(a, s, strlen(s));
}

char *arena_printf(Arena *a, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    va_list cp;
    va_copy(cp, ap);
    int needed = vsnprintf(NULL, 0, fmt, cp);
    va_end(cp);
    if (needed < 0) {
        va_end(ap);
        return arena_strdup(a, "");
    }
    char *p = (char *)arena_alloc(a, (size_t)needed + 1);
    if (p) vsnprintf(p, (size_t)needed + 1, fmt, ap);
    va_end(ap);
    return p;
}

void *arena_grow(Arena *a, const void *old, size_t old_size, size_t new_size) {
    void *p = arena_alloc(a, new_size);
    if (!p) return NULL;
    if (old && old_size) memcpy(p, old, old_size < new_size ? old_size : new_size);
    return p;
}

/* ------------------------------------------------------------------ */
/* StrBuf                                                              */
/* ------------------------------------------------------------------ */

void sb_init(StrBuf *b) {
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
}

void sb_free(StrBuf *b) {
    free(b->data);
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
}

void sb_reserve(StrBuf *b, size_t extra) {
    if (extra > (size_t)-1 - b->len - 1) {
        fputs("Iris: texto demasiado longo\n", stderr);
        exit(1);
    }
    size_t need = b->len + extra + 1;
    if (need <= b->cap) return;
    size_t cap = b->cap ? b->cap : 64;
    while (cap < need) {
        if (cap > ((size_t)-1) / 2) {
            cap = need;
            break;
        }
        cap *= 2;
    }
    char *p = (char *)realloc(b->data, cap);
    if (!p) {
        fputs("Iris: sem memória\n", stderr);
        exit(1);
    }
    b->data = p;
    b->cap = cap;
}

void sb_append_n(StrBuf *b, const char *s, size_t n) {
    sb_reserve(b, n);
    memcpy(b->data + b->len, s, n);
    b->len += n;
    b->data[b->len] = '\0';
}

void sb_append(StrBuf *b, const char *s) {
    if (s) sb_append_n(b, s, strlen(s));
}

void sb_append_char(StrBuf *b, char c) {
    sb_reserve(b, 1);
    b->data[b->len++] = c;
    b->data[b->len] = '\0';
}

void sb_appendf(StrBuf *b, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    va_list cp;
    va_copy(cp, ap);
    int needed = vsnprintf(NULL, 0, fmt, cp);
    va_end(cp);
    if (needed > 0) {
        sb_reserve(b, (size_t)needed);
        vsnprintf(b->data + b->len, b->cap - b->len, fmt, ap);
        b->len += (size_t)needed;
    }
    va_end(ap);
}

char *sb_take(StrBuf *b) {
    char *p = b->data;
    if (!p) {
        p = (char *)malloc(1);
        if (!p) {
            fputs("Iris: sem memória\n", stderr);
            exit(1);
        }
        p[0] = '\0';
    }
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
    return p;
}

/* ------------------------------------------------------------------ */
/* UTF-8                                                               */
/* ------------------------------------------------------------------ */

void iris_utf8_init(void) {
    static bool done = false;
    if (done) return;
    (void)setlocale(LC_CTYPE, "UTF-8");
    done = true;
}

size_t utf8_decode(const char *s, uint32_t *cp) {
    const unsigned char *u = (const unsigned char *)s;
    unsigned char c = u[0];
    if (c < 0x80) {
        *cp = c;
        return 1;
    }
    if ((c & 0xE0) == 0xC0 && (u[1] & 0xC0) == 0x80) {
        uint32_t v = ((uint32_t)(c & 0x1F) << 6) | (uint32_t)(u[1] & 0x3F);
        if (v >= 0x80) {
            *cp = v;
            return 2;
        }
    } else if ((c & 0xF0) == 0xE0 && (u[1] & 0xC0) == 0x80 && (u[2] & 0xC0) == 0x80) {
        uint32_t v = ((uint32_t)(c & 0x0F) << 12) | ((uint32_t)(u[1] & 0x3F) << 6) |
                     (uint32_t)(u[2] & 0x3F);
        if (v >= 0x800 && !(v >= 0xD800 && v <= 0xDFFF)) {
            *cp = v;
            return 3;
        }
    } else if ((c & 0xF8) == 0xF0 && (u[1] & 0xC0) == 0x80 && (u[2] & 0xC0) == 0x80 &&
               (u[3] & 0xC0) == 0x80) {
        uint32_t v = ((uint32_t)(c & 0x07) << 18) | ((uint32_t)(u[1] & 0x3F) << 12) |
                     ((uint32_t)(u[2] & 0x3F) << 6) | (uint32_t)(u[3] & 0x3F);
        if (v >= 0x10000 && v <= 0x10FFFF) {
            *cp = v;
            return 4;
        }
    }
    *cp = c;
    return 1;
}

size_t utf8_encode(uint32_t cp, char out[5]) {
    if (cp < 0x80) {
        out[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        out[0] = (char)(0xE0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    if (cp <= 0x10FFFF) {
        out[0] = (char)(0xF0 | (cp >> 18));
        out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
        out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[3] = (char)(0x80 | (cp & 0x3F));
        return 4;
    }
    out[0] = '?';
    return 1;
}

size_t utf8_count(const char *s) {
    size_t n = 0;
    const char *p = s ? s : "";
    while (*p) {
        uint32_t cp;
        p += utf8_decode(p, &cp);
        n++;
    }
    return n;
}

size_t utf8_offset(const char *s, size_t char_index) {
    size_t off = 0;
    while (char_index > 0 && s[off]) {
        uint32_t cp;
        off += utf8_decode(s + off, &cp);
        char_index--;
    }
    return off;
}

bool utf8_is_alpha(uint32_t cp) { return cp < 0x110000 && iswalpha((wint_t)cp) != 0; }
bool utf8_is_upper(uint32_t cp) { return cp < 0x110000 && iswupper((wint_t)cp) != 0; }
bool utf8_is_alnum(uint32_t cp) { return cp < 0x110000 && iswalnum((wint_t)cp) != 0; }
bool utf8_is_space(uint32_t cp) { return cp < 0x110000 && iswspace((wint_t)cp) != 0; }
bool utf8_is_mark(uint32_t cp) { return cp >= 0x0300 && cp <= 0x036F; }

bool utf8_valid(const char *s, size_t n) {
    size_t i = 0;
    while (i < n) {
        uint32_t cp;
        size_t used = utf8_decode(s + i, &cp);
        if (used == 1 && (unsigned char)s[i] >= 0x80) return false;
        i += used;
    }
    return true;
}

/* Remove espaços Unicode nas pontas; devolve o comprimento da parte útil. */
size_t utf8_trim_len(const char *s, size_t n, size_t *start_out) {
    size_t start = 0;
    while (start < n) {
        uint32_t cp;
        size_t used = utf8_decode(s + start, &cp);
        if (used > n - start) break;
        if (!utf8_is_space(cp)) break;
        start += used;
    }
    size_t end = n;
    while (end > start) {
        /* Recuar até ao início do último carácter. */
        size_t p = end - 1;
        while (p > start && ((unsigned char)s[p] & 0xC0) == 0x80) p--;
        uint32_t cp;
        size_t used = utf8_decode(s + p, &cp);
        if (p + used != end) break;
        if (!utf8_is_space(cp)) break;
        end = p;
    }
    if (start_out) *start_out = start;
    return end >= start ? end - start : 0;
}

char *utf8_trim_dup(Arena *a, const char *s) {
    size_t start = 0;
    size_t n = utf8_trim_len(s, strlen(s), &start);
    return arena_strndup(a, s + start, n);
}

/* ------------------------------------------------------------------ */
/* Ficheiros                                                           */
/* ------------------------------------------------------------------ */

bool read_file_bytes(const char *path, char **data, size_t *len, char *err, size_t errlen) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        if (err && errlen) snprintf(err, errlen, "%s", strerror(errno));
        return false;
    }
    StrBuf b;
    sb_init(&b);
    char chunk[8192];
    for (;;) {
        size_t got = fread(chunk, 1, sizeof(chunk), f);
        if (got) sb_append_n(&b, chunk, got);
        if (got < sizeof(chunk)) {
            if (ferror(f)) {
                if (err && errlen) snprintf(err, errlen, "%s", strerror(errno));
                fclose(f);
                sb_free(&b);
                return false;
            }
            break;
        }
    }
    fclose(f);
    size_t total = b.len;
    if (data) *data = sb_take(&b); else sb_free(&b);
    if (len) *len = total;
    return true;
}
