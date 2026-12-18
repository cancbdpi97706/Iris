/* Tela — lexer, parser, validador e compilador em C. */
#include "iris.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TELA_MAX_NODES 4096
#define TELA_LANGUAGE "Tela 1.0"

static void tela_error(TelaError *e, int line, int col, const char *fmt, ...) {
    if (!e) return;
    e->line = line; e->column = col;
    va_list ap; va_start(ap, fmt);
    vsnprintf(e->msg, sizeof(e->msg), fmt, ap);
    va_end(ap);
}

/* ================================================================== */
/* Léxico                                                             */
/* ================================================================== */

typedef enum {
    TT_IDENT, TT_TEXT, TT_NUMBER, TT_PERCENT, TT_HEX,
    TT_EQUALS, TT_NEWLINE, TT_EOF
} TTokKind;

typedef struct {
    TTokKind kind;
    char *s;
    int64_t i;
    double pct;
    Rgb rgb;
    int line, col;
} TToken;

typedef struct {
    TToken *v;
    int n, cap;
} TTokVec;

static bool ttok_push(Arena *a, TTokVec *v, TToken t) {
    if (v->n == v->cap) {
        int nc = v->cap ? v->cap * 2 : 64;
        TToken *nv = (TToken *)arena_grow(a, v->v, sizeof(TToken) * (size_t)v->cap, sizeof(TToken) * (size_t)nc);
        if (!nv) return false;
        v->v = nv; v->cap = nc;
    }
    v->v[v->n++] = t;
    return true;
}

typedef struct {
    const char *p;
    int line, col;
} TLexer;

static void tl_bump(TLexer *l, uint32_t *cp) {
    uint32_t c = 0;
    size_t used = utf8_decode(l->p, &c);
    if (cp) *cp = c;
    l->p += used;
    if (c == '\n') { l->line++; l->col = 1; } else l->col++;
}
static uint32_t tl_peek(TLexer *l) {
    uint32_t c = 0; utf8_decode(l->p, &c); return c;
}
static bool tl_ident_start(uint32_t c) { return utf8_is_alpha(c) || c == '_'; }
static bool tl_ident_cont(uint32_t c) { return utf8_is_alnum(c) || c == '_' || utf8_is_mark(c); }
static bool tl_hex_digit(unsigned char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}
static int tl_hex_val(unsigned char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return c - 'A' + 10;
}

static bool tela_lex(const char *src, Arena *a, TTokVec *out, TelaError *err) {
    iris_utf8_init();
    TLexer l = {src, 1, 1};
    out->v = NULL; out->n = out->cap = 0;
    while (*l.p) {
        unsigned char c = (unsigned char)l.p[0];
        if (c == ' ' || c == '\t' || c == '\r') { tl_bump(&l, NULL); continue; }
        if (c == '\n' || c == ';') {
            TToken t; memset(&t, 0, sizeof(t));
            t.kind = TT_NEWLINE; t.line = l.line; t.col = l.col;
            tl_bump(&l, NULL);
            if (!ttok_push(a, out, t)) return false;
            continue;
        }
        if (c == '/' && l.p[1] == '/') {
            while (*l.p && *l.p != '\n') tl_bump(&l, NULL);
            continue;
        }
        if (c == '#') {
            TToken t; memset(&t, 0, sizeof(t));
            t.kind = TT_HEX; t.line = l.line; t.col = l.col;
            tl_bump(&l, NULL);
            unsigned char bytes[6];
            for (int i = 0; i < 6; i++) {
                unsigned char h = (unsigned char)l.p[0];
                if (!tl_hex_digit(h)) {
                    tela_error(err, t.line, t.col, "cor hexadecimal deve ter exactamente 6 dígitos: #rrggbb");
                    return false;
                }
                bytes[i] = h;
                tl_bump(&l, NULL);
            }
            if (tl_hex_digit((unsigned char)l.p[0])) {
                tela_error(err, t.line, t.col, "cor hexadecimal com demasiados dígitos; use #rrggbb");
                return false;
            }
            t.rgb.r = (uint8_t)(tl_hex_val(bytes[0]) * 16 + tl_hex_val(bytes[1]));
            t.rgb.g = (uint8_t)(tl_hex_val(bytes[2]) * 16 + tl_hex_val(bytes[3]));
            t.rgb.b = (uint8_t)(tl_hex_val(bytes[4]) * 16 + tl_hex_val(bytes[5]));
            if (!ttok_push(a, out, t)) return false;
            continue;
        }
        if (c == '"') {
            TToken t; memset(&t, 0, sizeof(t));
            t.kind = TT_TEXT; t.line = l.line; t.col = l.col;
            tl_bump(&l, NULL);
            StrBuf s; sb_init(&s);
            for (;;) {
                if (!*l.p) {
                    tela_error(err, t.line, t.col, "texto sem aspa de fecho");
                    sb_free(&s); return false;
                }
                uint32_t cp = 0; tl_bump(&l, &cp);
                if (cp == '"') break;
                if (cp == '\\') {
                    if (!*l.p) {
                        tela_error(err, t.line, t.col, "escape incompleto no texto");
                        sb_free(&s); return false;
                    }
                    uint32_t esc = 0; tl_bump(&l, &esc);
                    switch (esc) {
                        case 'n': sb_append_char(&s, '\n'); break;
                        case 't': sb_append_char(&s, '\t'); break;
                        case 'r': sb_append_char(&s, '\r'); break;
                        case '"': sb_append_char(&s, '"'); break;
                        case '\\': sb_append_char(&s, '\\'); break;
                        default: {
                            char enc[5]; sb_append_char(&s, '\\');
                            size_t n = utf8_encode(esc, enc); sb_append_n(&s, enc, n); break;
                        }
                    }
                } else {
                    char enc[5]; size_t n = utf8_encode(cp, enc); sb_append_n(&s, enc, n);
                }
            }
            t.s = arena_strdup(a, s.data ? s.data : ""); sb_free(&s);
            if (!ttok_push(a, out, t)) return false;
            continue;
        }
        if (c == '=') {
            TToken t; memset(&t, 0, sizeof(t));
            t.kind = TT_EQUALS; t.line = l.line; t.col = l.col;
            tl_bump(&l, NULL);
            if (!ttok_push(a, out, t)) return false;
            continue;
        }
        if ((c >= '0' && c <= '9') || (c == '-' && l.p[1] >= '0' && l.p[1] <= '9')) {
            TToken t; memset(&t, 0, sizeof(t));
            t.line = l.line; t.col = l.col;
            StrBuf raw; sb_init(&raw);
            if (*l.p == '-') { sb_append_char(&raw, '-'); tl_bump(&l, NULL); }
            while (*l.p >= '0' && *l.p <= '9') { sb_append_char(&raw, *l.p); tl_bump(&l, NULL); }
            bool fractional = false;
            if (*l.p == '.' && l.p[1] >= '0' && l.p[1] <= '9') {
                fractional = true; sb_append_char(&raw, '.');
                tl_bump(&l, NULL);
                while (*l.p >= '0' && *l.p <= '9') { sb_append_char(&raw, *l.p); tl_bump(&l, NULL); }
            }
            if (*l.p == '%') {
                tl_bump(&l, NULL);
                errno = 0; char *end = NULL;
                double v = strtod(raw.data ? raw.data : "0", &end);
                if (errno == ERANGE || !end || *end) {
                    tela_error(err, t.line, t.col, "percentagem inválida '%s%%'", raw.data ? raw.data : "");
                    sb_free(&raw); return false;
                }
                t.kind = TT_PERCENT; t.pct = v; sb_free(&raw);
                if (!ttok_push(a, out, t)) return false;
                continue;
            }
            if (fractional) {
                tela_error(err, t.line, t.col, "números decimais só são aceites como percentagem (ex.: 54.5%%)");
                sb_free(&raw); return false;
            }
            errno = 0; char *end = NULL;
            long long v = strtoll(raw.data ? raw.data : "0", &end, 10);
            if (errno == ERANGE || !end || *end) {
                tela_error(err, t.line, t.col, "inteiro inválido '%s'", raw.data ? raw.data : "");
                sb_free(&raw); return false;
            }
            t.kind = TT_NUMBER; t.i = v; sb_free(&raw);
            if (!ttok_push(a, out, t)) return false;
            continue;
        }
        uint32_t cp = tl_peek(&l);
        if (tl_ident_start(cp)) {
            TToken t; memset(&t, 0, sizeof(t));
            t.kind = TT_IDENT; t.line = l.line; t.col = l.col;
            const char *start = l.p;
            tl_bump(&l, NULL);
            while (*l.p) {
                uint32_t nc = tl_peek(&l);
                if (!tl_ident_cont(nc)) break;
                tl_bump(&l, NULL);
            }
            t.s = arena_strndup(a, start, (size_t)(l.p - start));
            if (!ttok_push(a, out, t)) return false;
            continue;
        }
        {
            char shown[5]; size_t n = utf8_encode(cp, shown); shown[n] = '\0';
            tela_error(err, l.line, l.col, "caractere inesperado '%s'", shown);
            return false;
        }
    }
    TToken eof; memset(&eof, 0, sizeof(eof));
    eof.kind = TT_EOF; eof.line = l.line; eof.col = l.col;
    return ttok_push(a, out, eof);
}

/* ================================================================== */
/* Sintaxe                                                            */
/* ================================================================== */

typedef enum { PV_IDENT, PV_TEXT, PV_NUMBER, PV_PERCENT, PV_HEX } PValKind;
typedef struct {
    PValKind kind;
    char *s;
    int64_t i;
    double pct;
    Rgb rgb;
} PVal;

typedef struct { char *key; PVal value; int col; } TProp;
typedef struct {
    char *kind;
    char *id;
    TProp *props;
    int nprops, cap;
    int line;
} TStmt;

typedef struct {
    Arena *a;
    TToken *toks;
    int ntoks, pos;
    TelaError *err;
} TParser;

static bool tparse_error(TParser *p, int line, int col, const char *fmt, ...) {
    if (!p->err) return false;
    p->err->line = line; p->err->column = col;
    va_list ap; va_start(ap, fmt);
    vsnprintf(p->err->msg, sizeof(p->err->msg), fmt, ap);
    va_end(ap);
    return false;
}
static TToken *tpk(TParser *p) { return &p->toks[p->pos < p->ntoks ? p->pos : p->ntoks - 1]; }
static TToken ttake(TParser *p) {
    TToken t = *tpk(p);
    if (p->pos < p->ntoks - 1) p->pos++;
    return t;
}
static void tskip_newlines(TParser *p) { while (tpk(p)->kind == TT_NEWLINE) ttake(p); }
static bool tpush_prop(Arena *a, TStmt *s, TProp prop) {
    if (s->nprops == s->cap) {
        int nc = s->cap ? s->cap * 2 : 8;
        TProp *np = (TProp *)arena_grow(a, s->props, sizeof(TProp) * (size_t)s->cap, sizeof(TProp) * (size_t)nc);
        if (!np) return false;
        s->props = np; s->cap = nc;
    }
    s->props[s->nprops++] = prop;
    return true;
}
static TStmt *tparse_statement(TParser *p) {
    TToken start = ttake(p);
    if (start.kind != TT_IDENT) {
        tparse_error(p, start.line, start.col, "esperava o tipo do nó (por exemplo 'texto')");
        return NULL;
    }
    TToken idtok = ttake(p);
    if (idtok.kind != TT_IDENT) {
        tparse_error(p, idtok.line, idtok.col, "esperava um identificador depois de '%s'", start.s);
        return NULL;
    }
    TStmt *s = (TStmt *)arena_calloc(p->a, 1, sizeof(TStmt));
    s->kind = start.s; s->id = idtok.s; s->line = start.line;
    for (;;) {
        if (tpk(p)->kind == TT_NEWLINE || tpk(p)->kind == TT_EOF) break;
        TToken key = ttake(p);
        if (key.kind != TT_IDENT) {
            tparse_error(p, key.line, key.col, "esperava o nome de uma propriedade");
            return NULL;
        }
        TToken eq = ttake(p);
        if (eq.kind != TT_EQUALS) {
            tparse_error(p, eq.line, eq.col, "esperava '=' depois de '%s'", key.s);
            return NULL;
        }
        TToken vt = ttake(p);
        PVal v; memset(&v, 0, sizeof(v));
        switch (vt.kind) {
            case TT_IDENT: v.kind = PV_IDENT; v.s = vt.s; break;
            case TT_TEXT: v.kind = PV_TEXT; v.s = vt.s; break;
            case TT_NUMBER: v.kind = PV_NUMBER; v.i = vt.i; break;
            case TT_PERCENT: v.kind = PV_PERCENT; v.pct = vt.pct; break;
            case TT_HEX: v.kind = PV_HEX; v.rgb = vt.rgb; break;
            default:
                tparse_error(p, vt.line, vt.col, "valor inválido para '%s'", key.s);
                return NULL;
        }
        TProp prop = {key.s, v, key.col};
        if (!tpush_prop(p->a, s, prop)) return NULL;
    }
    if (s->nprops == 0) {
        tparse_error(p, start.line, start.col, "o nó '%s %s' não declara propriedades", s->kind, s->id);
        return NULL;
    }
    if (tpk(p)->kind == TT_NEWLINE) ttake(p);
    return s;
}

static bool tparse_document(TParser *p, TStmt ***out, int *nout) {
    TStmt **stmts = NULL; int n = 0, cap = 0;
    tskip_newlines(p);
    if (tpk(p)->kind == TT_EOF) {
        tparse_error(p, 1, 1, "documento Tela vazio");
        return false;
    }
    TStmt *first = tparse_statement(p);
    if (!first) return false;
    if (strcmp(first->kind, "ecra") != 0) {
        tparse_error(p, first->line, 1, "o documento deve começar por 'ecra'");
        return false;
    }
    stmts = (TStmt **)arena_alloc(p->a, sizeof(TStmt *) * (size_t)8); cap = 8;
    stmts[n++] = first;
    for (;;) {
        tskip_newlines(p);
        if (tpk(p)->kind == TT_EOF) break;
        TStmt *s = tparse_statement(p);
        if (!s) return false;
        if (n == cap) {
            int nc = cap * 2;
            TStmt **ns = (TStmt **)arena_grow(p->a, stmts, sizeof(TStmt *) * (size_t)cap, sizeof(TStmt *) * (size_t)nc);
            if (!ns) return false;
            stmts = ns; cap = nc;
        }
        stmts[n++] = s;
    }
    *out = stmts; *nout = n;
    return true;
}

/* ================================================================== */
/* Validação e compilação                                             */
/* ================================================================== */

typedef struct { char *name; Rgb rgb; } ThemeDef;
typedef struct { char *name; char *label; } ViewDef;

typedef struct {
    Arena *a;
    TelaError *err;
    ThemeDef *themes;
    int nt, capt;
    ViewDef *views;
    int nv, capv;
    int64_t *examples;
    int nex, capex;
} TCompiler;

static bool tc_has_theme(TCompiler *c, const char *name) {
    for (int i = 0; i < c->nt; i++) if (strcmp(c->themes[i].name, name) == 0) return true;
    return false;
}
static bool tc_has_view(TCompiler *c, const char *name) {
    for (int i = 0; i < c->nv; i++) if (strcmp(c->views[i].name, name) == 0) return true;
    return false;
}
static bool tc_has_example(TCompiler *c, int64_t n) {
    for (int i = 0; i < c->nex; i++) if (c->examples[i] == n) return true;
    return false;
}

static PVal **tc_props(TCompiler *c, TStmt *s, const char *const *allowed, int na) {
    PVal **out = (PVal **)arena_calloc(c->a, (size_t)na, sizeof(PVal *));
    for (int j = 0; j < s->nprops; j++) {
        int found = -1;
        for (int k = 0; k < na; k++) if (strcmp(allowed[k], s->props[j].key) == 0) { found = k; break; }
        if (found < 0) {
            tela_error(c->err, s->line, s->props[j].col, "propriedade desconhecida '%s' no nó '%s'", s->props[j].key, s->kind);
            return NULL;
        }
        if (out[found]) {
            tela_error(c->err, s->line, s->props[j].col, "propriedade repetida '%s'", s->props[j].key);
            return NULL;
        }
        out[found] = &s->props[j].value;
    }
    for (int k = 0; k < na; k++) {
        if (!out[k]) {
            tela_error(c->err, s->line, 1, "falta a propriedade '%s' no nó '%s'", allowed[k], s->kind);
            return NULL;
        }
    }
    return out;
}

static bool tc_text(TCompiler *c, TStmt *s, PVal *v, const char *prop, char **out) {
    if (v->kind != PV_TEXT) {
        tela_error(c->err, s->line, 1, "%s espera um texto entre aspas", prop); return false;
    }
    *out = v->s; return true;
}
static bool tc_ident(TCompiler *c, TStmt *s, PVal *v, const char *prop, char **out) {
    if (v->kind != PV_IDENT) {
        tela_error(c->err, s->line, 1, "%s espera um identificador", prop); return false;
    }
    *out = v->s; return true;
}
static bool tc_number(TCompiler *c, TStmt *s, PVal *v, const char *prop, int64_t *out) {
    if (v->kind != PV_NUMBER) {
        tela_error(c->err, s->line, 1, "%s espera um inteiro", prop); return false;
    }
    *out = v->i; return true;
}
static bool tc_hex(TCompiler *c, TStmt *s, PVal *v, const char *prop, Rgb *out) {
    if (v->kind != PV_HEX) {
        tela_error(c->err, s->line, 1, "%s espera uma cor hexadecimal #rrggbb", prop); return false;
    }
    *out = v->rgb; return true;
}
static TArg arg_int(int64_t v) { TArg a; memset(&a, 0, sizeof(a)); a.kind = TARG_INT; a.i = v; return a; }
static TArg arg_text(char *s) { TArg a; memset(&a, 0, sizeof(a)); a.kind = TARG_TEXT; a.s = s; return a; }
static TArg arg_id(char *s) { TArg a; memset(&a, 0, sizeof(a)); a.kind = TARG_ID; a.s = s; return a; }
static TArg arg_color(Rgb c) { TArg a; memset(&a, 0, sizeof(a)); a.kind = TARG_COLOR; a.color = c; return a; }
static TArg arg_pct(double p) { TArg a; memset(&a, 0, sizeof(a)); a.kind = TARG_PCT; a.pct = p; return a; }

static bool tc_coord(TCompiler *c, TStmt *s, PVal *v, const char *prop, TArg *out) {
    if (v->kind == PV_NUMBER) {
        if (v->i < 0) { tela_error(c->err, s->line, 1, "%s não pode ser negativo", prop); return false; }
        *out = arg_int(v->i); return true;
    }
    if (v->kind == PV_PERCENT) {
        if (v->pct < 0.0 || v->pct > 100.0) { tela_error(c->err, s->line, 1, "%s deve estar entre 0%% e 100%%", prop); return false; }
        *out = arg_pct(v->pct); return true;
    }
    tela_error(c->err, s->line, 1, "%s espera um inteiro ou uma percentagem", prop);
    return false;
}
static bool tc_color(TCompiler *c, TStmt *s, PVal *v, const char *prop, TArg *out) {
    if (v->kind == PV_HEX) { *out = arg_color(v->rgb); return true; }
    if (v->kind == PV_IDENT) {
        if (!tc_has_theme(c, v->s)) {
            tela_error(c->err, s->line, 1, "%s refere o tema desconhecido '%s'", prop, v->s); return false;
        }
        *out = arg_id(v->s); return true;
    }
    tela_error(c->err, s->line, 1, "%s espera uma cor (#rrggbb) ou um tema", prop);
    return false;
}

static TNode *tc_node(TCompiler *c, TStmt *s) {
    Arena *a = c->a;
    TNode *n = (TNode *)arena_calloc(a, 1, sizeof(TNode));
    n->kind = s->kind; n->id = s->id; n->view = arena_strdup(a, "");
    TArg args[8]; int na = 0;
    const char *kind = s->kind;
    if (strcmp(kind, "tema") == 0) {
        static const char *const al[] = {"cor"};
        PVal **p = tc_props(c, s, al, 1); if (!p) return NULL;
        Rgb rgb; if (!tc_hex(c, s, p[0], "cor", &rgb)) return NULL;
        args[na++] = arg_color(rgb);
    } else if (strcmp(kind, "vista") == 0) {
        static const char *const al[] = {"rotulo"};
        PVal **p = tc_props(c, s, al, 1); if (!p) return NULL;
        char *v; if (!tc_text(c, s, p[0], "rotulo", &v)) return NULL;
        args[na++] = arg_text(v);
    } else if (strcmp(kind, "camada") == 0) {
        static const char *const al[] = {"vista"};
        PVal **p = tc_props(c, s, al, 1); if (!p) return NULL;
        char *v; if (!tc_ident(c, s, p[0], "vista", &v)) return NULL;
        if (!tc_has_view(c, v)) { tela_error(c->err, s->line, 1, "camada refere a vista desconhecida '%s'", v); return NULL; }
        args[na++] = arg_id(v);
    } else if (strcmp(kind, "janela") == 0) {
        static const char *const al[] = {"x", "y", "w", "h", "tema"};
        PVal **p = tc_props(c, s, al, 5); if (!p) return NULL;
        for (int i = 0; i < 4; i++) if (!tc_coord(c, s, p[i], al[i], &args[na++])) return NULL;
        char *tema; if (!tc_ident(c, s, p[4], "tema", &tema)) return NULL;
        if (!tc_has_theme(c, tema)) { tela_error(c->err, s->line, 1, "tema refere o tema desconhecido '%s'", tema); return NULL; }
        args[na++] = arg_id(tema);
    } else if (strcmp(kind, "titulo") == 0 || strcmp(kind, "texto") == 0 || strcmp(kind, "texto_dir") == 0) {
        static const char *const al[] = {"x", "y", "w", "texto", "estilo", "cor"};
        PVal **p = tc_props(c, s, al, 6); if (!p) return NULL;
        for (int i = 0; i < 3; i++) if (!tc_coord(c, s, p[i], al[i], &args[na++])) return NULL;
        char *texto, *estilo; if (!tc_text(c, s, p[3], "texto", &texto) || !tc_ident(c, s, p[4], "estilo", &estilo)) return NULL;
        args[na++] = arg_text(texto); args[na++] = arg_id(estilo);
        if (!tc_color(c, s, p[5], "cor", &args[na++])) return NULL;
    } else if (strcmp(kind, "regua") == 0) {
        static const char *const al[] = {"x", "y", "w"};
        PVal **p = tc_props(c, s, al, 3); if (!p) return NULL;
        for (int i = 0; i < 3; i++) if (!tc_coord(c, s, p[i], al[i], &args[na++])) return NULL;
    } else if (strcmp(kind, "aba") == 0) {
        static const char *const al[] = {"x", "y", "w", "texto", "vista"};
        PVal **p = tc_props(c, s, al, 5); if (!p) return NULL;
        for (int i = 0; i < 3; i++) if (!tc_coord(c, s, p[i], al[i], &args[na++])) return NULL;
        char *texto, *vista; if (!tc_text(c, s, p[3], "texto", &texto) || !tc_ident(c, s, p[4], "vista", &vista)) return NULL;
        if (!tc_has_view(c, vista)) { tela_error(c->err, s->line, 1, "aba refere a vista desconhecida '%s'", vista); return NULL; }
        args[na++] = arg_text(texto); args[na++] = arg_id(vista);
    } else if (strcmp(kind, "endereco") == 0) {
        static const char *const al[] = {"x", "y", "w", "base", "caminho"};
        PVal **p = tc_props(c, s, al, 5); if (!p) return NULL;
        for (int i = 0; i < 3; i++) if (!tc_coord(c, s, p[i], al[i], &args[na++])) return NULL;
        char *base, *caminho; if (!tc_text(c, s, p[3], "base", &base) || !tc_text(c, s, p[4], "caminho", &caminho)) return NULL;
        args[na++] = arg_text(base); args[na++] = arg_text(caminho);
    } else if (strcmp(kind, "estado") == 0) {
        static const char *const al[] = {"x", "y", "w", "texto"};
        PVal **p = tc_props(c, s, al, 4); if (!p) return NULL;
        for (int i = 0; i < 3; i++) if (!tc_coord(c, s, p[i], al[i], &args[na++])) return NULL;
        char *text; if (!tc_text(c, s, p[3], "texto", &text)) return NULL; args[na++] = arg_text(text);
    } else if (strcmp(kind, "painel") == 0) {
        static const char *const al[] = {"x", "y", "w", "h", "titulo", "etiqueta"};
        PVal **p = tc_props(c, s, al, 6); if (!p) return NULL;
        for (int i = 0; i < 4; i++) if (!tc_coord(c, s, p[i], al[i], &args[na++])) return NULL;
        char *titulo, *etiqueta;
        if (!tc_text(c, s, p[4], "titulo", &titulo) || !tc_text(c, s, p[5], "etiqueta", &etiqueta)) return NULL;
        args[na++] = arg_text(titulo); args[na++] = arg_text(etiqueta);
    } else if (strcmp(kind, "editor") == 0 || strcmp(kind, "saida") == 0 || strcmp(kind, "exemplos") == 0 ||
               strcmp(kind, "cartoes") == 0 || strcmp(kind, "linhas") == 0 || strcmp(kind, "documentos") == 0) {
        static const char *const al[] = {"x", "y", "w", "h"};
        PVal **p = tc_props(c, s, al, 4); if (!p) return NULL;
        for (int i = 0; i < 4; i++) if (!tc_coord(c, s, p[i], al[i], &args[na++])) return NULL;
    } else if (strcmp(kind, "exemplo") == 0) {
        static const char *const al[] = {"numero", "titulo", "dica"};
        PVal **p = tc_props(c, s, al, 3); if (!p) return NULL;
        int64_t numero; char *titulo, *dica;
        if (!tc_number(c, s, p[0], "numero", &numero)) return NULL;
        if (numero < 1) { tela_error(c->err, s->line, 1, "numero de exemplo deve ser positivo"); return NULL; }
        if (tc_has_example(c, numero)) { tela_error(c->err, s->line, 1, "exemplo %lld declarado mais de uma vez", (long long)numero); return NULL; }
        if (c->nex == c->capex) {
            int nc = c->capex ? c->capex * 2 : 8;
            c->examples = (int64_t *)arena_grow(a, c->examples, sizeof(int64_t) * (size_t)c->capex, sizeof(int64_t) * (size_t)nc);
            c->capex = nc;
        }
        c->examples[c->nex++] = numero;
        if (!tc_text(c, s, p[1], "titulo", &titulo) || !tc_text(c, s, p[2], "dica", &dica)) return NULL;
        args[na++] = arg_int(numero); args[na++] = arg_text(titulo); args[na++] = arg_text(dica);
    } else if (strcmp(kind, "linha") == 0) {
        static const char *const al[] = {"codigo", "rotulo"};
        PVal **p = tc_props(c, s, al, 2); if (!p) return NULL;
        char *codigo, *rotulo; if (!tc_text(c, s, p[0], "codigo", &codigo) || !tc_text(c, s, p[1], "rotulo", &rotulo)) return NULL;
        args[na++] = arg_text(codigo); args[na++] = arg_text(rotulo);
    } else if (strcmp(kind, "entrada") == 0) {
        static const char *const al[] = {"x", "y", "w", "prompt"};
        PVal **p = tc_props(c, s, al, 4); if (!p) return NULL;
        for (int i = 0; i < 3; i++) if (!tc_coord(c, s, p[i], al[i], &args[na++])) return NULL;
        char *prompt; if (!tc_text(c, s, p[3], "prompt", &prompt)) return NULL; args[na++] = arg_text(prompt);
    } else if (strcmp(kind, "documento") == 0) {
        static const char *const al[] = {"tipo", "texto"};
        PVal **p = tc_props(c, s, al, 2); if (!p) return NULL;
        char *tipo, *texto; if (!tc_ident(c, s, p[0], "tipo", &tipo) || !tc_text(c, s, p[1], "texto", &texto)) return NULL;
        if (strcmp(tipo, "secao") != 0 && strcmp(tipo, "linha") != 0 && strcmp(tipo, "comandos") != 0) {
            tela_error(c->err, s->line, 1, "tipo de documento desconhecido '%s'; use secao, linha ou comandos", tipo); return NULL;
        }
        args[na++] = arg_id(tipo); args[na++] = arg_text(texto);
    } else if (strcmp(kind, "comando") == 0) {
        static const char *const al[] = {"texto", "descricao"};
        PVal **p = tc_props(c, s, al, 2); if (!p) return NULL;
        char *texto, *descricao; if (!tc_text(c, s, p[0], "texto", &texto) || !tc_text(c, s, p[1], "descricao", &descricao)) return NULL;
        args[na++] = arg_text(texto); args[na++] = arg_text(descricao);
    } else {
        tela_error(c->err, s->line, 1, "tipo de nó desconhecido '%s'", kind);
        return NULL;
    }
    n->nargs = (size_t)na;
    if (na > 0) {
        n->args = (TArg *)arena_alloc(a, sizeof(TArg) * (size_t)na);
        memcpy(n->args, args, sizeof(TArg) * (size_t)na);
    }
    return n;
}

bool tela_compile(const char *src, Arena *arena, TNode **root_out, TelaError *err) {
    iris_utf8_init();
    TTokVec toks; memset(&toks, 0, sizeof(toks));
    if (!tela_lex(src, arena, &toks, err)) return false;
    TParser parser; memset(&parser, 0, sizeof(parser));
    parser.a = arena; parser.toks = toks.v; parser.ntoks = toks.n; parser.err = err;
    TStmt **stmts = NULL; int nstmts = 0;
    if (!tparse_document(&parser, &stmts, &nstmts)) return false;
    if (nstmts > TELA_MAX_NODES) {
        tela_error(err, 1, 1, "documento com mais de %d nós", TELA_MAX_NODES);
        return false;
    }
    TCompiler c; memset(&c, 0, sizeof(c));
    c.a = arena; c.err = err;
    bool have_root = false;
    char *root_id = NULL;
    int64_t root_w = 0, root_h = 0;
    for (int i = 0; i < nstmts; i++) {
        TStmt *s = stmts[i];
        if (strcmp(s->kind, "ecra") == 0) {
            static const char *const al[] = {"largura", "altura"};
            PVal **p = tc_props(&c, s, al, 2); if (!p) return false;
            int64_t w, h;
            if (!tc_number(&c, s, p[0], "largura", &w) || !tc_number(&c, s, p[1], "altura", &h)) return false;
            if (w <= 0 || h <= 0) { tela_error(err, s->line, 1, "largura e altura do ecrã devem ser positivas"); return false; }
            if (have_root) { tela_error(err, s->line, 1, "o documento só pode declarar um 'ecra'"); return false; }
            have_root = true; root_id = s->id; root_w = w; root_h = h;
        } else if (strcmp(s->kind, "tema") == 0) {
            static const char *const al[] = {"cor"};
            PVal **p = tc_props(&c, s, al, 1); if (!p) return false;
            Rgb rgb; if (!tc_hex(&c, s, p[0], "cor", &rgb)) return false;
            if (tc_has_theme(&c, s->id)) { tela_error(err, s->line, 1, "tema '%s' declarado mais de uma vez", s->id); return false; }
            if (c.nt == c.capt) {
                int nc = c.capt ? c.capt * 2 : 16;
                c.themes = (ThemeDef *)arena_grow(arena, c.themes, sizeof(ThemeDef) * (size_t)c.capt, sizeof(ThemeDef) * (size_t)nc);
                c.capt = nc;
            }
            c.themes[c.nt++] = (ThemeDef){s->id, rgb};
        } else if (strcmp(s->kind, "vista") == 0) {
            static const char *const al[] = {"rotulo"};
            PVal **p = tc_props(&c, s, al, 1); if (!p) return false;
            char *label; if (!tc_text(&c, s, p[0], "rotulo", &label)) return false;
            if (tc_has_view(&c, s->id)) { tela_error(err, s->line, 1, "vista '%s' declarada mais de uma vez", s->id); return false; }
            if (c.nv == c.capv) {
                int nc = c.capv ? c.capv * 2 : 8;
                c.views = (ViewDef *)arena_grow(arena, c.views, sizeof(ViewDef) * (size_t)c.capv, sizeof(ViewDef) * (size_t)nc);
                c.capv = nc;
            }
            c.views[c.nv++] = (ViewDef){s->id, label};
        }
    }
    if (!have_root) {
        tela_error(err, 1, 1, "documento sem 'ecra' (ex.: ecra iris_tui largura=80 altura=24)");
        return false;
    }
    TNode *root = (TNode *)arena_calloc(arena, 1, sizeof(TNode));
    root->kind = arena_strdup(arena, "ecra");
    root->id = root_id;
    root->view = arena_strdup(arena, "");
    root->nargs = 2;
    root->args = (TArg *)arena_alloc(arena, sizeof(TArg) * 2);
    root->args[0] = arg_int(root_w); root->args[1] = arg_int(root_h);
    root->nchildren = (size_t)(nstmts - 1);
    if (root->nchildren > 0) root->children = (TNode **)arena_alloc(arena, sizeof(TNode *) * root->nchildren);
    for (int i = 1; i < nstmts; i++) {
        TNode *child = tc_node(&c, stmts[i]);
        if (!child) return false;
        root->children[i - 1] = child;
    }
    *root_out = root;
    return true;
}

static long long arg_ll(TNode *n, size_t i, long long def) {
    return (n && i < n->nargs && n->args[i].kind == TARG_INT) ? (long long)n->args[i].i : def;
}
static const char *arg_text_or_empty(TNode *n, size_t i) {
    return (n && i < n->nargs && n->args[i].kind == TARG_TEXT && n->args[i].s) ? n->args[i].s : "";
}

bool tela_summary(const char *src, char **summary, TelaError *err) {
    Arena *a = arena_new();
    TNode *root = NULL;
    if (!tela_compile(src, a, &root, err)) { arena_free(a); return false; }
    int themes = 0, examples = 0, commands = 0, panels = 0, texts = 0;
    StrBuf views; sb_init(&views);
    int view_count = 0;
    for (size_t i = 0; i < root->nchildren; i++) {
        TNode *n = root->children[i];
        if (strcmp(n->kind, "tema") == 0) themes++;
        else if (strcmp(n->kind, "vista") == 0) {
            if (view_count++) sb_append(&views, ", ");
            sb_appendf(&views, "%s=%s", n->id, arg_text_or_empty(n, 0));
        } else if (strcmp(n->kind, "exemplo") == 0) examples++;
        else if (strcmp(n->kind, "comando") == 0) commands++;
        else if (strcmp(n->kind, "painel") == 0) panels++;
        else if (strcmp(n->kind, "titulo") == 0 || strcmp(n->kind, "texto") == 0 || strcmp(n->kind, "texto_dir") == 0) texts++;
    }
    StrBuf out; sb_init(&out);
    sb_appendf(&out, "%s — front-end da Iris\n", TELA_LANGUAGE);
    sb_appendf(&out, "ecrã: %s %lldx%lld\n", root->id, arg_ll(root, 0, 0), arg_ll(root, 1, 0));
    sb_appendf(&out, "nós: %zu (%d temas, %d vistas, %d exemplos, %d comandos)\n",
               root->nchildren, themes, view_count, examples, commands);
    sb_appendf(&out, "vistas: %s\n", views.data ? views.data : "");
    sb_appendf(&out, "componentes: %d painéis, %d textos\n", panels, texts);
    sb_append(&out, "tipos: texto, número, percentagem, cor, identificador\n");
    sb_append(&out, "saída: árvore Node consumida pelo renderizador ANSI/framebuffer\n");
    sb_free(&views);
    *summary = sb_take(&out);
    arena_free(a);
    return true;
}
