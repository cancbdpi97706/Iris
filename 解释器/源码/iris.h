/* Iris — implementação nativa em C. Utilidades, linguagem e Tela. */
#ifndef IRIS_H
#define IRIS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* ------------------------------------------------------------------ */
/* Arena de execução: toda a AST/termos de uma execução vive aqui.     */
/* ------------------------------------------------------------------ */

typedef struct ArenaBlock ArenaBlock;
typedef struct Arena {
    ArenaBlock *head;
} Arena;

Arena *arena_new(void);
void arena_free(Arena *a);
void *arena_alloc(Arena *a, size_t size);
void *arena_calloc(Arena *a, size_t count, size_t size);
char *arena_strdup(Arena *a, const char *s);
char *arena_strndup(Arena *a, const char *s, size_t n);
char *arena_printf(Arena *a, const char *fmt, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 2, 3)))
#endif
    ;
void *arena_grow(Arena *a, const void *old, size_t old_size, size_t new_size);

/* ------------------------------------------------------------------ */
/* Bufs de texto com memória do sistema.                               */
/* ------------------------------------------------------------------ */

typedef struct StrBuf {
    char *data;
    size_t len;
    size_t cap;
} StrBuf;

void sb_init(StrBuf *b);
void sb_free(StrBuf *b);
void sb_reserve(StrBuf *b, size_t extra);
void sb_append_n(StrBuf *b, const char *s, size_t n);
void sb_append(StrBuf *b, const char *s);
void sb_append_char(StrBuf *b, char c);
void sb_appendf(StrBuf *b, const char *fmt, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 2, 3)))
#endif
    ;
char *sb_take(StrBuf *b);

/* ------------------------------------------------------------------ */
/* UTF-8: contagem, descodificação, classificação e espaços.           */
/* ------------------------------------------------------------------ */

void iris_utf8_init(void);
size_t utf8_decode(const char *s, uint32_t *cp);
size_t utf8_encode(uint32_t cp, char out[5]);
size_t utf8_count(const char *s);
size_t utf8_offset(const char *s, size_t char_index);
bool utf8_is_alpha(uint32_t cp);
bool utf8_is_upper(uint32_t cp);
bool utf8_is_alnum(uint32_t cp);
bool utf8_is_space(uint32_t cp);
bool utf8_is_mark(uint32_t cp);
bool utf8_valid(const char *s, size_t n);
char *utf8_trim_dup(Arena *a, const char *s);
size_t utf8_trim_len(const char *s, size_t n, size_t *start_out);

/* ------------------------------------------------------------------ */
/* Leitura de ficheiros inteiros.                                      */
/* ------------------------------------------------------------------ */

bool read_file_bytes(const char *path, char **data, size_t *len, char *err, size_t errlen);

/* ------------------------------------------------------------------ */
/* Linguagem Iris.                                                     */
/* ------------------------------------------------------------------ */

typedef struct IrisError {
    int line;
    char msg[512];
} IrisError;

/* Devolve 0 em sucesso e 1 em erro. *output é entregue ao chamador (free). */
int iris_execute(const char *src, char **output);

/* ------------------------------------------------------------------ */
/* Tela — linguagem declarativa da interface.                          */
/* ------------------------------------------------------------------ */

typedef struct Rgb {
    uint8_t r;
    uint8_t g;
    uint8_t b;
} Rgb;

typedef enum {
    TARG_ID,
    TARG_INT,
    TARG_PCT,
    TARG_TEXT,
    TARG_COLOR
} TArgKind;

typedef struct TArg {
    TArgKind kind;
    char *s;
    int64_t i;
    double pct;
    Rgb color;
} TArg;

typedef struct TNode {
    char *kind;
    char *id;
    TArg *args;
    size_t nargs;
    char *view;
    struct TNode **children;
    size_t nchildren;
} TNode;

typedef struct TelaError {
    int line;
    int column;
    char msg[512];
} TelaError;

/* Compila para a arena fornecida; a raiz é um nó "ecra". */
bool tela_compile(const char *src, Arena *arena, TNode **root, TelaError *err);
/* Compila e produz o resumo textual de `iris tela`. */
bool tela_summary(const char *src, char **summary, TelaError *err);

#endif
