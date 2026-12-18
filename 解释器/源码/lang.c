/* Iris — front end, unificador, SLD e runtime imperativo, tudo em C. */
#include "iris.h"

#include <errno.h>
#include <float.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* ================================================================== */
/* Termos                                                             */
/* ================================================================== */

typedef enum { T_VAR, T_ATOM, T_INT, T_FLOAT, T_STR, T_COMPOUND, T_LIST } TermKind;

typedef struct Term Term;
struct Term {
    TermKind kind;
    union {
        int var;
        char *name;
        int64_t integer;
        double number;
        struct { char *name; Term **args; int n; } compound;
        struct { Term **items; int n; Term *tail; } list;
    } u;
};

static Term *term_new(Arena *a, TermKind k) {
    Term *t = (Term *)arena_calloc(a, 1, sizeof(Term));
    t->kind = k;
    return t;
}
static Term *t_var(Arena *a, int id) { Term *t = term_new(a, T_VAR); t->u.var = id; return t; }
static Term *t_atom(Arena *a, const char *s) { Term *t = term_new(a, T_ATOM); t->u.name = arena_strdup(a, s); return t; }
static Term *t_int(Arena *a, int64_t v) { Term *t = term_new(a, T_INT); t->u.integer = v; return t; }
static Term *t_float(Arena *a, double v) { Term *t = term_new(a, T_FLOAT); t->u.number = v; return t; }
static Term *t_str(Arena *a, const char *s) { Term *t = term_new(a, T_STR); t->u.name = arena_strdup(a, s); return t; }
static Term *t_comp(Arena *a, const char *name, Term **args, int n) {
    Term *t = term_new(a, T_COMPOUND);
    t->u.compound.name = arena_strdup(a, name);
    t->u.compound.n = n;
    if (n > 0) {
        t->u.compound.args = (Term **)arena_alloc(a, sizeof(Term *) * (size_t)n);
        memcpy(t->u.compound.args, args, sizeof(Term *) * (size_t)n);
    }
    return t;
}
static Term *t_list(Arena *a, Term **items, int n, Term *tail) {
    Term *t = term_new(a, T_LIST);
    t->u.list.n = n;
    t->u.list.tail = tail;
    if (n > 0) {
        t->u.list.items = (Term **)arena_alloc(a, sizeof(Term *) * (size_t)n);
        memcpy(t->u.list.items, items, sizeof(Term *) * (size_t)n);
    }
    return t;
}
static Term *t_empty_list(Arena *a) { return t_list(a, NULL, 0, NULL); }
static bool term_is_nil(const Term *t) {
    return t && t->kind == T_LIST && t->u.list.n == 0 && t->u.list.tail == NULL;
}

/* ================================================================== */
/* Diagnóstico                                                        */
/* ================================================================== */

static void set_err(IrisError *e, int line, const char *fmt, ...) {
    if (!e) return;
    e->line = line;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(e->msg, sizeof(e->msg), fmt, ap);
    va_end(ap);
}

/* ================================================================== */
/* Léxico                                                             */
/* ================================================================== */

typedef enum {
    TK_ATOM, TK_VAR, TK_INT, TK_FLOAT, TK_STR,
    TK_LPAREN, TK_RPAREN, TK_LBRACKET, TK_RBRACKET, TK_BAR, TK_COMMA, TK_DOT,
    TK_OP, TK_EOF
} TokKind;

typedef struct {
    TokKind kind;
    char *s;
    int64_t i;
    double f;
    int line;
} Token;

typedef struct {
    Token *v;
    int n, cap;
} TokVec;

static bool tok_push(Arena *a, TokVec *vec, Token t) {
    if (vec->n == vec->cap) {
        int cap = vec->cap ? vec->cap * 2 : 64;
        Token *nv = (Token *)arena_grow(a, vec->v, sizeof(Token) * (size_t)vec->cap,
                                         sizeof(Token) * (size_t)cap);
        if (!nv) return false;
        vec->v = nv;
        vec->cap = cap;
    }
    vec->v[vec->n++] = t;
    return true;
}

static bool is_ident_start_cp(uint32_t cp) { return utf8_is_alpha(cp) || cp == '_'; }
static bool is_ident_cont_cp(uint32_t cp) { return utf8_is_alnum(cp) || cp == '_' || utf8_is_mark(cp); }

static bool lex_source(const char *src, Arena *a, TokVec *out, IrisError *err) {
    iris_utf8_init();
    size_t i = 0;
    int line = 1;
    size_t len = strlen(src);
    out->v = NULL; out->n = out->cap = 0;
    while (i < len) {
        unsigned char c = (unsigned char)src[i];
        if (c == '\n') { line++; i++; continue; }
        if (c == ' ' || c == '\t' || c == '\r' || c == '\v' || c == '\f') { i++; continue; }
        if (c == '%') { while (i < len && src[i] != '\n') i++; continue; }
        if (c == '"') {
            int start_line = line;
            i++;
            StrBuf s; sb_init(&s);
            bool closed = false;
            while (i < len) {
                unsigned char ch = (unsigned char)src[i];
                if (ch == '"') { i++; closed = true; break; }
                if (ch == '\\') {
                    i++;
                    if (i >= len) break;
                    switch (src[i]) {
                        case 'n': sb_append_char(&s, '\n'); break;
                        case 't': sb_append_char(&s, '\t'); break;
                        case 'r': sb_append_char(&s, '\r'); break;
                        case '"': sb_append_char(&s, '"'); break;
                        case '\\': sb_append_char(&s, '\\'); break;
                        default: sb_append_char(&s, src[i]); break;
                    }
                    i++;
                } else {
                    if (ch == '\n') line++;
                    sb_append_char(&s, (char)ch);
                    i++;
                }
            }
            if (!closed) {
                set_err(err, line, "cadeia de caracteres não terminada");
                sb_free(&s);
                return false;
            }
            Token t = {TK_STR, sb_take(&s), 0, 0.0, start_line};
            if (!tok_push(a, out, t)) return false;
            continue;
        }
        if (c >= '0' && c <= '9') {
            size_t start = i;
            while (i < len && src[i] >= '0' && src[i] <= '9') i++;
            bool is_float = false;
            if (i + 1 < len && src[i] == '.' && src[i + 1] >= '0' && src[i + 1] <= '9') {
                is_float = true;
                i++;
                while (i < len && src[i] >= '0' && src[i] <= '9') i++;
            }
            char *text = arena_strndup(a, src + start, i - start);
            Token t; memset(&t, 0, sizeof(t));
            t.kind = is_float ? TK_FLOAT : TK_INT;
            t.line = line;
            if (is_float) {
                errno = 0;
                char *end = NULL;
                double v = strtod(text, &end);
                if (errno == ERANGE || !end || *end) {
                    set_err(err, line, "número inválido");
                    return false;
                }
                t.f = v;
            } else {
                errno = 0;
                char *end = NULL;
                long long v = strtoll(text, &end, 10);
                if (errno == ERANGE || !end || *end) {
                    set_err(err, line, "número inválido");
                    return false;
                }
                t.i = (int64_t)v;
            }
            if (!tok_push(a, out, t)) return false;
            continue;
        }
        uint32_t cp = 0;
        size_t used = utf8_decode(src + i, &cp);
        if (is_ident_start_cp(cp)) {
            size_t start = i;
            i += used;
            while (i < len) {
                uint32_t nc;
                size_t nu = utf8_decode(src + i, &nc);
                if (!is_ident_cont_cp(nc)) break;
                i += nu;
            }
            char *word = arena_strndup(a, src + start, i - start);
            uint32_t first = 0;
            utf8_decode(word, &first);
            Token t; memset(&t, 0, sizeof(t));
            t.kind = (utf8_is_upper(first) || strcmp(word, "_") == 0) ? TK_VAR : TK_ATOM;
            t.s = word;
            t.line = line;
            if (!tok_push(a, out, t)) return false;
            continue;
        }
        Token t; memset(&t, 0, sizeof(t)); t.line = line;
        const char *rest = src + i;
        if (strncmp(rest, "=:=", 3) == 0) { t.kind = TK_OP; t.s = arena_strdup(a, "=:="); i += 3; }
        else if (strncmp(rest, "=\\=", 3) == 0) { t.kind = TK_OP; t.s = arena_strdup(a, "=\\="); i += 3; }
        else if (strncmp(rest, "\\=", 2) == 0) { t.kind = TK_OP; t.s = arena_strdup(a, "\\="); i += 2; }
        else if (strncmp(rest, ">=", 2) == 0) { t.kind = TK_OP; t.s = arena_strdup(a, ">="); i += 2; }
        else if (strncmp(rest, "=<", 2) == 0 || strncmp(rest, "<=", 2) == 0) { t.kind = TK_OP; t.s = arena_strdup(a, "=<"); i += 2; }
        else if (strncmp(rest, "**", 2) == 0) { t.kind = TK_OP; t.s = arena_strdup(a, "**"); i += 2; }
        else if (c == '(') { t.kind = TK_LPAREN; i++; }
        else if (c == ')') { t.kind = TK_RPAREN; i++; }
        else if (c == '[') { t.kind = TK_LBRACKET; i++; }
        else if (c == ']') { t.kind = TK_RBRACKET; i++; }
        else if (c == '|') { t.kind = TK_BAR; i++; }
        else if (c == ',') { t.kind = TK_COMMA; i++; }
        else if (c == '.') { t.kind = TK_DOT; i++; }
        else if (strchr("+-*/%=<>!;", (int)c) && c != '%') {
            t.kind = TK_OP;
            char buf[2] = {(char)c, 0};
            t.s = arena_strdup(a, buf);
            i++;
        } else {
            char shown[8]; size_t enc = utf8_encode(cp, shown); shown[enc] = '\0';
            set_err(err, line, "caráter inesperado '%s'", shown);
            return false;
        }
        if (!tok_push(a, out, t)) return false;
    }
    Token eof; memset(&eof, 0, sizeof(eof)); eof.kind = TK_EOF; eof.line = line;
    return tok_push(a, out, eof);
}

/* ================================================================== */
/* AST                                                                */
/* ================================================================== */

typedef enum { S_LET, S_ASSIGN, S_PRINT, S_PRINTLINE, S_NEWLINE, S_IF, S_WHILE, S_RETURN, S_EXPR } StmtKind;
typedef struct Stmt Stmt;
typedef struct { Stmt **v; int n, cap; } StmtVec;
struct Stmt {
    StmtKind kind;
    int line;
    char *name;
    Term *value;
    Term **args;
    int nargs;
    Term *cond;
    StmtVec then_block;
    StmtVec else_block;
    StmtVec body;
};

typedef struct { char *name; Term *value; } VarSlot;
typedef struct { VarSlot *v; int n, cap; } ScopeData;

typedef struct {
    Stmt **body;
    int nbody;
    int line;
} MainDecl;

typedef struct {
    char *name;
    char **params;
    int nparams;
    Stmt **body;
    int nbody;
    int line;
} FunctionDecl;

typedef struct {
    Term *head;
    Term **body;
    int nbody;
    int nvars;
} Clause;

typedef struct {
    Term **goals;
    int ngoals;
    char **vars;
    int *ids;
    int nvars;
    int nvar_entries;
    int line;
} Query;

typedef enum { I_CLAUSE, I_QUERY, I_FUNCTION, I_MAIN } ItemKind;
typedef struct {
    ItemKind kind;
    union {
        Clause clause;
        Query query;
        FunctionDecl function;
        MainDecl main;
    } u;
} Item;

typedef struct { Item **v; int n, cap; } ItemVec;

static bool stmt_push(Arena *a, StmtVec *vec, Stmt *s) {
    if (vec->n == vec->cap) {
        int cap = vec->cap ? vec->cap * 2 : 8;
        Stmt **nv = (Stmt **)arena_grow(a, vec->v, sizeof(Stmt *) * (size_t)vec->cap,
                                        sizeof(Stmt *) * (size_t)cap);
        if (!nv) return false;
        vec->v = nv; vec->cap = cap;
    }
    vec->v[vec->n++] = s;
    return true;
}

static bool termvec_push(Arena *a, Term ***vec, int *n, int *cap, Term *t) {
    if (*n == *cap) {
        int nc = *cap ? *cap * 2 : 8;
        Term **nv = (Term **)arena_grow(a, *vec, sizeof(Term *) * (size_t)*cap,
                                         sizeof(Term *) * (size_t)nc);
        if (!nv) return false;
        *vec = nv; *cap = nc;
    }
    (*vec)[(*n)++] = t;
    return true;
}

static bool item_push(Arena *a, ItemVec *vec, Item *item) {
    if (vec->n == vec->cap) {
        int cap = vec->cap ? vec->cap * 2 : 8;
        Item **nv = (Item **)arena_grow(a, vec->v, sizeof(Item *) * (size_t)vec->cap,
                                        sizeof(Item *) * (size_t)cap);
        if (!nv) return false;
        vec->v = nv; vec->cap = cap;
    }
    vec->v[vec->n++] = item;
    return true;
}

/* ================================================================== */
/* Analisador sintático                                               */
/* ================================================================== */

typedef struct {
    Arena *a;
    Token *toks;
    int ntoks;
    int pos;
    char **vars;
    int *var_ids;
    int nvars_entries, vars_cap; /* total de variáveis, incluindo anónimas */
    char **order;
    int *order_ids;
    int norder, order_cap;
    IrisError *err;
} Parser;

static Token *pk(Parser *p) { return &p->toks[p->pos < p->ntoks ? p->pos : p->ntoks - 1]; }
static Token *pk_at(Parser *p, int off) {
    int i = p->pos + off;
    return &p->toks[i < p->ntoks ? i : p->ntoks - 1];
}
static int p_line(Parser *p) { return pk(p)->line; }
static Token p_advance(Parser *p) {
    Token t = *pk(p);
    if (p->pos < p->ntoks - 1) p->pos++;
    return t;
}
static bool p_is_atom(Parser *p, const char *s) { return pk(p)->kind == TK_ATOM && strcmp(pk(p)->s, s) == 0; }
static bool p_is_op(Parser *p, const char *s) { return pk(p)->kind == TK_OP && strcmp(pk(p)->s, s) == 0; }
static bool p_err(Parser *p, int line, const char *fmt, ...) {
    if (!p->err) return false;
    p->err->line = line;
    va_list ap; va_start(ap, fmt);
    vsnprintf(p->err->msg, sizeof(p->err->msg), fmt, ap);
    va_end(ap);
    return false;
}
static void p_reset_vars(Parser *p) { p->nvars_entries = 0; p->norder = 0; }

static int p_var_id(Parser *p, const char *name) {
    if (strcmp(name, "_") == 0) return p->nvars_entries++;
    for (int i = 0; i < p->norder; i++) {
        if (strcmp(p->order[i], name) == 0) return p->order_ids[i];
    }
    int id = p->nvars_entries++;
    if (p->norder == p->order_cap) {
        int cap = p->order_cap ? p->order_cap * 2 : 8;
        p->order = (char **)arena_grow(p->a, p->order, sizeof(char *) * (size_t)p->order_cap,
                                        sizeof(char *) * (size_t)cap);
        p->order_ids = (int *)arena_grow(p->a, p->order_ids, sizeof(int) * (size_t)p->order_cap,
                                          sizeof(int) * (size_t)cap);
        p->order_cap = cap;
    }
    p->order[p->norder] = arena_strdup(p->a, name);
    p->order_ids[p->norder] = id;
    p->norder++;
    return id;
}

static bool p_expect_kind(Parser *p, TokKind kind, const char *what) {
    if (pk(p)->kind == kind) { p_advance(p); return true; }
    return p_err(p, p_line(p), "esperava %s", what);
}
static bool p_expect_atom(Parser *p, const char *want, const char *what) {
    if (p_is_atom(p, want)) { p_advance(p); return true; }
    return p_err(p, p_line(p), "esperava %s", what);
}
static bool p_take_ident(Parser *p, const char *what, char **out) {
    if (pk(p)->kind != TK_ATOM) return p_err(p, p_line(p), "esperava %s", what);
    *out = p_advance(p).s;
    return true;
}
static bool p_take_op(Parser *p, const char *op) {
    if (p_is_op(p, op)) { p_advance(p); return true; }
    return p_err(p, p_line(p), "esperava '%s'", op);
}

static Stmt *new_stmt(Arena *a, StmtKind kind, int line) {
    Stmt *s = (Stmt *)arena_calloc(a, 1, sizeof(Stmt));
    s->kind = kind; s->line = line;
    return s;
}

static Term *parse_expr(Parser *p, int min_prec);
static Term *parse_prefix(Parser *p);
static bool parse_goals(Parser *p, Term ***out, int *nout);
static bool parse_stmt_block(Parser *p, const char *stop1, const char *stop2, StmtVec *out);
static bool parse_stmt(Parser *p, Stmt **out);
static bool parse_function(Parser *p, Item **out);

typedef struct { const char *op; int prec; bool right; int count; } OpInfo;

static bool op_info(Parser *p, OpInfo *oi) {
    Token *t = pk(p);
    if (t->kind == TK_ATOM) {
        if (strcmp(t->s, "é") == 0) { *oi = (OpInfo){"é", 20, false, 1}; return true; }
        if (strcmp(t->s, "não_unifica") == 0) { *oi = (OpInfo){"\\=", 20, false, 1}; return true; }
        if (strcmp(t->s, "não") == 0 && pk_at(p, 1)->kind == TK_ATOM && strcmp(pk_at(p, 1)->s, "unifica") == 0) {
            *oi = (OpInfo){"\\=", 20, false, 2}; return true;
        }
        if (strcmp(t->s, "módulo") == 0) { *oi = (OpInfo){"módulo", 60, false, 1}; return true; }
        return false;
    }
    if (t->kind != TK_OP) return false;
    const char *s = t->s;
    if (strcmp(s, "=") == 0) { *oi = (OpInfo){"=", 20, false, 1}; return true; }
    if (strcmp(s, "\\=") == 0) { *oi = (OpInfo){"\\=", 20, false, 1}; return true; }
    if (strcmp(s, "=:=") == 0) { *oi = (OpInfo){"=:=", 30, false, 1}; return true; }
    if (strcmp(s, "=\\=") == 0) { *oi = (OpInfo){"=\\=", 30, false, 1}; return true; }
    if (strcmp(s, ">") == 0) { *oi = (OpInfo){">", 30, false, 1}; return true; }
    if (strcmp(s, "<") == 0) { *oi = (OpInfo){"<", 30, false, 1}; return true; }
    if (strcmp(s, ">=") == 0) { *oi = (OpInfo){">=", 30, false, 1}; return true; }
    if (strcmp(s, "=<") == 0) { *oi = (OpInfo){"=<", 30, false, 1}; return true; }
    if (strcmp(s, "+") == 0) { *oi = (OpInfo){"+", 50, false, 1}; return true; }
    if (strcmp(s, "-") == 0) { *oi = (OpInfo){"-", 50, false, 1}; return true; }
    if (strcmp(s, "*") == 0) { *oi = (OpInfo){"*", 60, false, 1}; return true; }
    if (strcmp(s, "/") == 0) { *oi = (OpInfo){"/", 60, false, 1}; return true; }
    if (strcmp(s, "%") == 0) { *oi = (OpInfo){"%", 60, false, 1}; return true; }
    if (strcmp(s, "**") == 0) { *oi = (OpInfo){"**", 70, true, 1}; return true; }
    return false;
}

static Term *parse_expr(Parser *p, int min_prec) {
    Term *lhs = parse_prefix(p);
    if (!lhs) return NULL;
    OpInfo oi;
    while (op_info(p, &oi)) {
        if (oi.prec < min_prec) break;
        for (int i = 0; i < oi.count; i++) p_advance(p);
        int next_min = oi.right ? oi.prec : oi.prec + 1;
        Term *rhs = parse_expr(p, next_min);
        if (!rhs) return NULL;
        Term *args[2] = {lhs, rhs};
        lhs = t_comp(p->a, oi.op, args, 2);
    }
    return lhs;
}

static Term *parse_prefix(Parser *p) {
    Token t = p_advance(p);
    if (t.kind == TK_OP && strcmp(t.s, "-") == 0) {
        Term *inner = parse_expr(p, 80);
        if (!inner) return NULL;
        Term *args[2] = {t_int(p->a, 0), inner};
        return t_comp(p->a, "-", args, 2);
    }
    if (t.kind == TK_INT) return t_int(p->a, t.i);
    if (t.kind == TK_FLOAT) return t_float(p->a, t.f);
    if (t.kind == TK_STR) return t_str(p->a, t.s);
    if (t.kind == TK_VAR) return t_var(p->a, p_var_id(p, t.s));
    if (t.kind == TK_ATOM) {
        if (strcmp(t.s, "nada") == 0 && pk(p)->kind != TK_LPAREN) return t_empty_list(p->a);
        if (pk(p)->kind == TK_LPAREN) {
            p_advance(p);
            Term **args = NULL; int n = 0, cap = 0;
            if (pk(p)->kind != TK_RPAREN) {
                for (;;) {
                    Term *arg = parse_expr(p, 0);
                    if (!arg) return NULL;
                    if (!termvec_push(p->a, &args, &n, &cap, arg)) return NULL;
                    if (pk(p)->kind == TK_COMMA) { p_advance(p); continue; }
                    break;
                }
            }
            if (!p_expect_kind(p, TK_RPAREN, "')' após os argumentos")) return NULL;
            return t_comp(p->a, t.s, args, n);
        }
        return t_atom(p->a, t.s);
    }
    if (t.kind == TK_LPAREN) {
        Term *inner = parse_expr(p, 0);
        if (!inner || !p_expect_kind(p, TK_RPAREN, "')'")) return NULL;
        return inner;
    }
    if (t.kind == TK_LBRACKET) {
        Term **items = NULL; int n = 0, cap = 0; Term *tail = NULL;
        if (pk(p)->kind != TK_RBRACKET) {
            for (;;) {
                Term *item = parse_expr(p, 0);
                if (!item) return NULL;
                if (!termvec_push(p->a, &items, &n, &cap, item)) return NULL;
                if (pk(p)->kind == TK_BAR) {
                    p_advance(p);
                    tail = parse_expr(p, 0);
                    if (!tail) return NULL;
                    break;
                }
                if (pk(p)->kind == TK_COMMA) { p_advance(p); continue; }
                break;
            }
        }
        if (!p_expect_kind(p, TK_RBRACKET, "']' após a lista")) return NULL;
        return t_list(p->a, items, n, tail);
    }
    p_err(p, t.line, "token inesperado no termo");
    return NULL;
}

static bool parse_goals(Parser *p, Term ***out, int *nout) {
    Term **goals = NULL; int n = 0, cap = 0;
    if (pk(p)->kind == TK_DOT) { *out = NULL; *nout = 0; return true; }
    for (;;) {
        Term *g = parse_expr(p, 0);
        if (!g) return false;
        if (!termvec_push(p->a, &goals, &n, &cap, g)) return false;
        if (pk(p)->kind == TK_COMMA) { p_advance(p); continue; }
        break;
    }
    *out = goals; *nout = n;
    return true;
}

static Term *parse_or(Parser *p);
static Term *parse_and(Parser *p);
static Term *parse_not(Parser *p);

static Term *parse_cond(Parser *p) { return parse_or(p); }

static Term *parse_or(Parser *p) {
    Term *lhs = parse_and(p);
    if (!lhs) return NULL;
    while (p_is_atom(p, "ou")) {
        p_advance(p);
        Term *rhs = parse_and(p);
        if (!rhs) return NULL;
        Term *args[2] = {lhs, rhs};
        lhs = t_comp(p->a, "ou", args, 2);
    }
    return lhs;
}
static Term *parse_and(Parser *p) {
    Term *lhs = parse_not(p);
    if (!lhs) return NULL;
    while (p_is_atom(p, "e")) {
        p_advance(p);
        Term *rhs = parse_not(p);
        if (!rhs) return NULL;
        Term *args[2] = {lhs, rhs};
        lhs = t_comp(p->a, "e", args, 2);
    }
    return lhs;
}
static Term *parse_not(Parser *p) {
    if (p_is_atom(p, "não") && !(pk_at(p, 1)->kind == TK_ATOM && strcmp(pk_at(p, 1)->s, "unifica") == 0)) {
        p_advance(p);
        Term *inner = parse_not(p);
        if (!inner) return NULL;
        Term *arg[1] = {inner};
        return t_comp(p->a, "não", arg, 1);
    }
    return parse_expr(p, 0);
}

static bool parse_stmt_block(Parser *p, const char *stop1, const char *stop2, StmtVec *out) {
    out->v = NULL; out->n = out->cap = 0;
    while (pk(p)->kind != TK_EOF && !p_is_atom(p, stop1) && !(stop2 && p_is_atom(p, stop2))) {
        Stmt *s = NULL;
        if (!parse_stmt(p, &s)) return false;
        if (!stmt_push(p->a, out, s)) return false;
    }
    if (pk(p)->kind == TK_EOF) return p_err(p, p_line(p), "bloco sem 'fim'");
    return true;
}

static bool parse_stmt(Parser *p, Stmt **out) {
    int line = p_line(p);
    if (p_is_atom(p, "seja")) {
        p_advance(p);
        char *name = NULL;
        if (!p_take_ident(p, "um nome de variável após 'seja'", &name)) return false;
        if (!p_take_op(p, "=")) return false;
        Term *value = parse_expr(p, 0);
        if (!value) return false;
        if (!p_expect_kind(p, TK_DOT, "'.' após a declaração")) return false;
        Stmt *s = new_stmt(p->a, S_LET, line); s->name = name; s->value = value; *out = s; return true;
    }
    if (p_is_atom(p, "se")) {
        p_advance(p);
        Term *cond = parse_cond(p);
        if (!cond) return false;
        if (!p_expect_atom(p, "então", "'então' após a condição")) return false;
        Stmt *s = new_stmt(p->a, S_IF, line);
        s->cond = cond;
        if (!parse_stmt_block(p, "senão", "fim", &s->then_block)) return false;
        if (p_is_atom(p, "senão")) {
            p_advance(p);
            if (!parse_stmt_block(p, "fim", NULL, &s->else_block)) return false;
        }
        if (!p_expect_atom(p, "fim", "'fim' para fechar o 'se'")) return false;
        if (!p_expect_kind(p, TK_DOT, "'.' após 'fim'")) return false;
        *out = s; return true;
    }
    if (p_is_atom(p, "enquanto")) {
        p_advance(p);
        Term *cond = parse_cond(p);
        if (!cond) return false;
        if (!p_expect_atom(p, "fazer", "'fazer' após a condição do ciclo")) return false;
        Stmt *s = new_stmt(p->a, S_WHILE, line);
        s->cond = cond;
        if (!parse_stmt_block(p, "fim", NULL, &s->body)) return false;
        if (!p_expect_atom(p, "fim", "'fim' para fechar o 'enquanto'")) return false;
        if (!p_expect_kind(p, TK_DOT, "'.' após 'fim'")) return false;
        *out = s; return true;
    }
    if (p_is_atom(p, "retornar")) {
        p_advance(p);
        Term *value = parse_expr(p, 0);
        if (!value) return false;
        if (!p_expect_kind(p, TK_DOT, "'.' após o retorno")) return false;
        Stmt *s = new_stmt(p->a, S_RETURN, line); s->value = value; *out = s; return true;
    }
    if (p_is_atom(p, "escrever") || p_is_atom(p, "escrever_linha")) {
        bool lineout = p_is_atom(p, "escrever_linha");
        p_advance(p);
        if (!p_expect_kind(p, TK_LPAREN, "'(' após 'escrever'")) return false;
        Term **args = NULL; int n = 0, cap = 0;
        if (pk(p)->kind != TK_RPAREN) {
            for (;;) {
                Term *arg = parse_expr(p, 0);
                if (!arg) return false;
                if (!termvec_push(p->a, &args, &n, &cap, arg)) return false;
                if (pk(p)->kind == TK_COMMA) { p_advance(p); continue; }
                break;
            }
        }
        if (!p_expect_kind(p, TK_RPAREN, "')' após os argumentos de 'escrever'")) return false;
        if (!p_expect_kind(p, TK_DOT, "'.' após 'escrever'")) return false;
        Stmt *s = new_stmt(p->a, lineout ? S_PRINTLINE : S_PRINT, line);
        s->args = args; s->nargs = n; *out = s; return true;
    }
    if (p_is_atom(p, "nl")) {
        p_advance(p);
        if (!p_expect_kind(p, TK_DOT, "'.' após 'nl'")) return false;
        *out = new_stmt(p->a, S_NEWLINE, line); return true;
    }
    if (pk(p)->kind == TK_ATOM && pk_at(p, 1)->kind == TK_OP && strcmp(pk_at(p, 1)->s, "=") == 0) {
        char *name = p_advance(p).s;
        p_advance(p);
        Term *value = parse_expr(p, 0);
        if (!value) return false;
        if (!p_expect_kind(p, TK_DOT, "'.' após a atribuição")) return false;
        Stmt *s = new_stmt(p->a, S_ASSIGN, line); s->name = name; s->value = value; *out = s; return true;
    }
    Term *value = parse_expr(p, 0);
    if (!value) return false;
    if (!p_expect_kind(p, TK_DOT, "'.' após a instrução")) return false;
    Stmt *s = new_stmt(p->a, S_EXPR, line); s->value = value; *out = s; return true;
}

static bool parse_function(Parser *p, Item **out) {
    int line = p_line(p);
    p_advance(p);
    char *name = NULL;
    if (!p_take_ident(p, "um nome de função", &name)) return false;
    if (!p_expect_kind(p, TK_LPAREN, "'(' após o nome da função")) return false;
    char **params = NULL; int nparams = 0, cap = 0;
    if (pk(p)->kind != TK_RPAREN) {
        for (;;) {
            char *param = NULL;
            if (!p_take_ident(p, "um parâmetro", &param)) return false;
            for (int i = 0; i < nparams; i++) {
                if (strcmp(params[i], param) == 0) return p_err(p, line, "parâmetro duplicado '%s'", param);
            }
            if (nparams == cap) {
                int nc = cap ? cap * 2 : 4;
                params = (char **)arena_grow(p->a, params, sizeof(char *) * (size_t)cap, sizeof(char *) * (size_t)nc);
                cap = nc;
            }
            params[nparams++] = param;
            if (pk(p)->kind == TK_COMMA) { p_advance(p); continue; }
            break;
        }
    }
    if (!p_expect_kind(p, TK_RPAREN, "')' após os parâmetros")) return false;
    StmtVec body;
    if (!parse_stmt_block(p, "fim", NULL, &body)) return false;
    if (!p_expect_atom(p, "fim", "'fim' para fechar a função")) return false;
    if (!p_expect_kind(p, TK_DOT, "'.' após 'fim'")) return false;
    Item *it = (Item *)arena_calloc(p->a, 1, sizeof(Item));
    it->kind = I_FUNCTION;
    it->u.function = (FunctionDecl){name, params, nparams, body.v, body.n, line};
    *out = it; return true;
}

static bool parse_program(Parser *p, ItemVec *items) {
    items->v = NULL; items->n = items->cap = 0;
    while (pk(p)->kind != TK_EOF) {
        if (p_is_atom(p, "consultar")) {
            int line = p_line(p);
            p_advance(p);
            p_reset_vars(p);
            Term **goals = NULL; int ngoals = 0;
            if (!parse_goals(p, &goals, &ngoals)) return false;
            if (!p_expect_kind(p, TK_DOT, "'.' após a consulta")) return false;
            Item *it = (Item *)arena_calloc(p->a, 1, sizeof(Item));
            it->kind = I_QUERY;
            Query q; memset(&q, 0, sizeof(q));
            q.goals = goals; q.ngoals = ngoals; q.line = line;
            q.nvars = p->nvars_entries; q.nvar_entries = p->norder;
            if (p->norder > 0) {
                q.vars = (char **)arena_alloc(p->a, sizeof(char *) * (size_t)p->norder);
                q.ids = (int *)arena_alloc(p->a, sizeof(int) * (size_t)p->norder);
                memcpy(q.vars, p->order, sizeof(char *) * (size_t)p->norder);
                memcpy(q.ids, p->order_ids, sizeof(int) * (size_t)p->norder);
            }
            it->u.query = q;
            if (!item_push(p->a, items, it)) return false;
            continue;
        }
        if (p_is_atom(p, "facto") || p_is_atom(p, "afirmar")) {
            p_advance(p);
            p_reset_vars(p);
            Term *head = parse_prefix(p);
            if (!head) return false;
            if (!p_expect_kind(p, TK_DOT, "'.' após o facto")) return false;
            Item *it = (Item *)arena_calloc(p->a, 1, sizeof(Item));
            it->kind = I_CLAUSE;
            it->u.clause = (Clause){head, NULL, 0, p->nvars_entries};
            if (!item_push(p->a, items, it)) return false;
            continue;
        }
        if (p_is_atom(p, "regra")) {
            p_advance(p);
            p_reset_vars(p);
            Term *head = NULL, *bodyv = NULL; Term **body = NULL; int nbody = 0;
            if (p_is_atom(p, "quando")) {
                p_advance(p);
                if (!parse_goals(p, &body, &nbody)) return false;
                if (!p_expect_atom(p, "então", "'então' após o corpo da regra")) return false;
                head = parse_prefix(p);
                if (!head) return false;
            } else {
                head = parse_prefix(p);
                if (!head) return false;
                if (!p_expect_atom(p, "quando", "'quando' após a cabeça da regra")) return false;
                if (!parse_goals(p, &body, &nbody)) return false;
            }
            (void)bodyv;
            if (!p_expect_kind(p, TK_DOT, "'.' após a regra")) return false;
            Item *it = (Item *)arena_calloc(p->a, 1, sizeof(Item));
            it->kind = I_CLAUSE;
            it->u.clause = (Clause){head, body, nbody, p->nvars_entries};
            if (!item_push(p->a, items, it)) return false;
            continue;
        }
        if (p_is_atom(p, "funcao")) {
            p_reset_vars(p);
            Item *it = NULL;
            if (!parse_function(p, &it)) return false;
            if (!item_push(p->a, items, it)) return false;
            continue;
        }
        if (p_is_atom(p, "início") || p_is_atom(p, "inicio")) {
            int line = p_line(p);
            p_advance(p);
            p_reset_vars(p);
            StmtVec body;
            if (!parse_stmt_block(p, "fim", NULL, &body)) return false;
            if (!p_expect_atom(p, "fim", "'fim' para fechar o bloco início")) return false;
            if (!p_expect_kind(p, TK_DOT, "'.' após 'fim'")) return false;
            Item *it = (Item *)arena_calloc(p->a, 1, sizeof(Item));
            it->kind = I_MAIN;
            it->u.main = (MainDecl){body.v, body.n, line};
            if (!item_push(p->a, items, it)) return false;
            continue;
        }
        return p_err(p, p_line(p), "esperava 'facto', 'afirmar', 'regra', 'consultar', 'funcao' ou 'início'");
    }
    return true;
}

/* ================================================================== */
/* Formatação e aritmética de termos                                  */
/* ================================================================== */

static void fmt_num(char *buf, size_t n, double f) {
    if (!isfinite(f)) {
        if (isnan(f)) snprintf(buf, n, "NaN");
        else snprintf(buf, n, "%sinf", f < 0 ? "-" : "");
        return;
    }
    if (f == 0.0) { snprintf(buf, n, "0"); return; }
    if (floor(f) == f && fabs(f) < 1e15) {
        snprintf(buf, n, "%.0f", f);
        return;
    }
    snprintf(buf, n, "%.15g", f);
}

static void escape_append(StrBuf *b, const char *s) {
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        switch (*p) {
            case '\\': sb_append(b, "\\\\"); break;
            case '"': sb_append(b, "\\\""); break;
            case '\n': sb_append(b, "\\n"); break;
            case '\t': sb_append(b, "\\t"); break;
            case '\r': sb_append(b, "\\r"); break;
            default: sb_append_char(b, (char)*p); break;
        }
    }
}

typedef struct Bind Bind;
static Term *bind_deref(Bind *b, Term *t);
static void format_term(Bind *b, Term *t, StrBuf *out);
static bool bind_unify(Bind *b, Term *x, Term *y);

static void format_deref_term(Bind *b, Term *t, StrBuf *out) {
    t = bind_deref(b, t);
    switch (t->kind) {
        case T_VAR: sb_appendf(out, "_G%d", t->u.var); break;
        case T_ATOM: sb_append(out, t->u.name); break;
        case T_INT: sb_appendf(out, "%lld", (long long)t->u.integer); break;
        case T_FLOAT: {
            char buf[64]; fmt_num(buf, sizeof(buf), t->u.number); sb_append(out, buf); break;
        }
        case T_STR:
            sb_append_char(out, '"'); escape_append(out, t->u.name); sb_append_char(out, '"'); break;
        case T_COMPOUND:
            sb_append(out, t->u.compound.name); sb_append_char(out, '(');
            for (int i = 0; i < t->u.compound.n; i++) {
                if (i) sb_append(out, ", ");
                format_term(b, t->u.compound.args[i], out);
            }
            sb_append_char(out, ')');
            break;
        case T_LIST: {
            sb_append_char(out, '[');
            bool first = true;
            for (int i = 0; i < t->u.list.n; i++) {
                if (!first) sb_append(out, ", ");
                format_term(b, t->u.list.items[i], out);
                first = false;
            }
            Term *tail = t->u.list.tail;
            while (tail) {
                Term *d = bind_deref(b, tail);
                if (d->kind == T_LIST) {
                    for (int i = 0; i < d->u.list.n; i++) {
                        if (!first) sb_append(out, ", ");
                        format_term(b, d->u.list.items[i], out);
                        first = false;
                    }
                    tail = d->u.list.tail;
                    if (!tail) break;
                } else {
                    if (!first) sb_append(out, ", ");
                    sb_append_char(out, '|');
                    format_term(b, d, out);
                    break;
                }
            }
            sb_append_char(out, ']');
            break;
        }
    }
}

static void format_term(Bind *b, Term *t, StrBuf *out) { format_deref_term(b, t, out); }

static void format_raw(Bind *b, Term *t, StrBuf *out) {
    Term *d = bind_deref(b, t);
    if (d->kind == T_STR) sb_append(out, d->u.name);
    else format_deref_term(b, d, out);
}

/* ================================================================== */
/* Unificação                                                         */
/* ================================================================== */

struct Bind {
    Arena *arena;
    Term **slots;
    int n, cap;
    int *trail;
    int tn, tcap;
};

static void bind_init(Bind *b, Arena *a) { memset(b, 0, sizeof(*b)); b->arena = a; }
static void bind_free(Bind *b) { free(b->slots); free(b->trail); memset(b, 0, sizeof(*b)); }
static int bind_fresh(Bind *b) {
    if (b->n == b->cap) {
        int nc = b->cap ? b->cap * 2 : 32;
        Term **ns = (Term **)realloc(b->slots, sizeof(Term *) * (size_t)nc);
        if (!ns) { fputs("Iris: sem memória\n", stderr); exit(1); }
        b->slots = ns; b->cap = nc;
    }
    b->slots[b->n] = NULL;
    return b->n++;
}
static int bind_mark(Bind *b) { return b->tn; }
static void bind_undo(Bind *b, int mark) {
    while (b->tn > mark) {
        int id = b->trail[--b->tn];
        b->slots[id] = NULL;
    }
}
static Term *bind_deref(Bind *b, Term *t) {
    while (t->kind == T_VAR) {
        int id = t->u.var;
        if (id < 0 || id >= b->n || !b->slots[id]) break;
        t = b->slots[id];
    }
    return t;
}
static bool bind_occurs(Bind *b, int id, Term *t) {
    t = bind_deref(b, t);
    if (t->kind == T_VAR) return t->u.var == id;
    if (t->kind == T_COMPOUND) {
        for (int i = 0; i < t->u.compound.n; i++) if (bind_occurs(b, id, t->u.compound.args[i])) return true;
    } else if (t->kind == T_LIST) {
        for (int i = 0; i < t->u.list.n; i++) if (bind_occurs(b, id, t->u.list.items[i])) return true;
        if (t->u.list.tail && bind_occurs(b, id, t->u.list.tail)) return true;
    }
    return false;
}
static bool bind_put(Bind *b, int id, Term *t) {
    if (bind_occurs(b, id, t)) return false;
    if (b->tn == b->tcap) {
        int nc = b->tcap ? b->tcap * 2 : 32;
        int *nt = (int *)realloc(b->trail, sizeof(int) * (size_t)nc);
        if (!nt) { fputs("Iris: sem memória\n", stderr); exit(1); }
        b->trail = nt; b->tcap = nc;
    }
    b->slots[id] = t;
    b->trail[b->tn++] = id;
    return true;
}
static bool bind_unify_lists(Bind *b, Term **xs, int nx, Term *xt, Term **ys, int ny, Term *yt);
static bool assignable_number(Term *a, Term *b) {
    double x, y;
    if (a->kind == T_INT) x = (double)a->u.integer; else if (a->kind == T_FLOAT) x = a->u.number; else return false;
    if (b->kind == T_INT) y = (double)b->u.integer; else if (b->kind == T_FLOAT) y = b->u.number; else return false;
    return fabs(x - y) < DBL_EPSILON;
}
static bool bind_unify(Bind *b, Term *x, Term *y) {
    x = bind_deref(b, x); y = bind_deref(b, y);
    if (x->kind == T_VAR && y->kind == T_VAR && x->u.var == y->u.var) return true;
    if (x->kind == T_VAR) return bind_put(b, x->u.var, y);
    if (y->kind == T_VAR) return bind_put(b, y->u.var, x);
    if (x->kind == T_ATOM && y->kind == T_ATOM) return strcmp(x->u.name, y->u.name) == 0;
    if ((x->kind == T_INT || x->kind == T_FLOAT) && (y->kind == T_INT || y->kind == T_FLOAT))
        return assignable_number(x, y);
    if (x->kind == T_STR && y->kind == T_STR) return strcmp(x->u.name, y->u.name) == 0;
    if (x->kind == T_COMPOUND && y->kind == T_COMPOUND) {
        if (x->u.compound.n != y->u.compound.n || strcmp(x->u.compound.name, y->u.compound.name) != 0) return false;
        for (int i = 0; i < x->u.compound.n; i++) {
            if (!bind_unify(b, x->u.compound.args[i], y->u.compound.args[i])) return false;
        }
        return true;
    }
    if (x->kind == T_LIST && y->kind == T_LIST)
        return bind_unify_lists(b, x->u.list.items, x->u.list.n, x->u.list.tail,
                                y->u.list.items, y->u.list.n, y->u.list.tail);
    return false;
}
static Term *empty_list_singleton(void) {
    static Term t;
    t.kind = T_LIST;
    t.u.list.items = NULL;
    t.u.list.n = 0;
    t.u.list.tail = NULL;
    return &t;
}

static bool bind_unify_lists(Bind *b, Term **xs, int nx, Term *xt, Term **ys, int ny, Term *yt) {
    if (nx == 0 && ny == 0) {
        if (!xt && !yt) return true;
        if (xt && yt) return bind_unify(b, xt, yt);
        if (xt) return bind_unify(b, xt, empty_list_singleton());
        return bind_unify(b, yt, empty_list_singleton());
    }
    if (nx == 0) {
        if (!xt) return false;
        Term *tail = bind_deref(b, xt);
        if (term_is_nil(tail)) return false;
        Term *other = t_list(b->arena, ys, ny, yt);
        return bind_unify(b, tail, other);
    }
    if (ny == 0) {
        if (!yt) return false;
        Term *tail = bind_deref(b, yt);
        if (term_is_nil(tail)) return false;
        Term *other = t_list(b->arena, xs, nx, xt);
        return bind_unify(b, tail, other);
    }
    if (!bind_unify(b, xs[0], ys[0])) return false;
    return bind_unify_lists(b, xs + 1, nx - 1, xt, ys + 1, ny - 1, yt);
}

/* ================================================================== */
/* Base de cláusulas, instanciação e SLD                              */
/* ================================================================== */

typedef struct Database {
    Clause **clauses;
    int n, cap;
} Database;

static bool db_push(Database *db, Clause *c) {
    if (db->n == db->cap) {
        int nc = db->cap ? db->cap * 2 : 16;
        Clause **nv = (Clause **)realloc(db->clauses, sizeof(Clause *) * (size_t)nc);
        if (!nv) return false;
        db->clauses = nv; db->cap = nc;
    }
    db->clauses[db->n++] = c;
    return true;
}

static bool clause_matches(const Clause *c, const char *name, int arity) {
    if (c->head->kind == T_COMPOUND)
        return c->head->u.compound.n == arity && strcmp(c->head->u.compound.name, name) == 0;
    if (c->head->kind == T_ATOM)
        return arity == 0 && strcmp(c->head->u.name, name) == 0;
    return false;
}
static bool db_has_pred(const Database *db, const char *name, int arity) {
    for (int i = 0; i < db->n; i++) if (clause_matches(db->clauses[i], name, arity)) return true;
    return false;
}

static Term *instantiate(Arena *a, Term *t, const int *map, int mapn) {
    switch (t->kind) {
        case T_VAR:
            if (t->u.var >= 0 && t->u.var < mapn) return t_var(a, map[t->u.var]);
            return t_var(a, t->u.var);
        case T_ATOM: return t_atom(a, t->u.name);
        case T_INT: return t_int(a, t->u.integer);
        case T_FLOAT: return t_float(a, t->u.number);
        case T_STR: return t_str(a, t->u.name);
        case T_COMPOUND: {
            Term *args[64];
            Term **heap = NULL;
            int n = t->u.compound.n;
            Term **dst = n <= 64 ? args : (heap = (Term **)arena_alloc(a, sizeof(Term *) * (size_t)n));
            for (int i = 0; i < n; i++) dst[i] = instantiate(a, t->u.compound.args[i], map, mapn);
            return t_comp(a, t->u.compound.name, dst, n);
            (void)heap;
        }
        case T_LIST: {
            Term *tmp[64];
            Term **heap = NULL;
            int n = t->u.list.n;
            Term **dst = n <= 64 ? tmp : (heap = (Term **)arena_alloc(a, sizeof(Term *) * (size_t)n));
            for (int i = 0; i < n; i++) dst[i] = instantiate(a, t->u.list.items[i], map, mapn);
            Term *tail = t->u.list.tail ? instantiate(a, t->u.list.tail, map, mapn) : NULL;
            return t_list(a, dst, n, tail);
            (void)heap;
        }
    }
    return t_atom(a, "");
}

typedef struct { const char *name; int id; } QVar;
typedef struct {
    Database *db;
    Arena *arena;
    StrBuf out;
    int solutions;
    bool printed_yes;
    int depth_limit;
} Solver;

static bool solve_goals(Solver *s, Term **goals, int ngoals, Bind *b, QVar *qv, int nqv, int depth, IrisError *err);

static bool solve_prefixed(Solver *s, Term **prefix, int np, Term **rest, int nr,
                           Bind *b, QVar *qv, int nqv, int depth, IrisError *err) {
    int total = np + nr;
    if (total == 0) return solve_goals(s, NULL, 0, b, qv, nqv, depth, err);
    Term **goals = (Term **)malloc(sizeof(Term *) * (size_t)total);
    if (!goals) { fputs("Iris: sem memória\n", stderr); exit(1); }
    if (np > 0) memcpy(goals, prefix, sizeof(Term *) * (size_t)np);
    if (nr > 0) memcpy(goals + np, rest, sizeof(Term *) * (size_t)nr);
    bool ok = solve_goals(s, goals, total, b, qv, nqv, depth, err);
    free(goals);
    return ok;
}

static Term *num_result_logical(Arena *a, int64_t iv, double fv) {
    if (fabs((double)iv - fv) < 1e-12 && fabs(fv) < 1e15) return t_int(a, iv);
    return t_float(a, fv);
}

static Term *eval_num_logical(Solver *s, Bind *b, Term *t, IrisError *err) {
    t = bind_deref(b, t);
    if (t->kind == T_INT || t->kind == T_FLOAT) return t;
    if (t->kind == T_VAR) {
        set_err(err, 0, "aritmética sobre variável não ligada _G%d", t->u.var);
        return NULL;
    }
    if (t->kind == T_COMPOUND && t->u.compound.n == 2) {
        const char *op = t->u.compound.name;
        Term *a = eval_num_logical(s, b, t->u.compound.args[0], err);
        if (!a) return NULL;
        Term *c = eval_num_logical(s, b, t->u.compound.args[1], err);
        if (!c) return NULL;
        int64_t ai = a->kind == T_INT ? a->u.integer : (int64_t)a->u.number;
        int64_t ci = c->kind == T_INT ? c->u.integer : (int64_t)c->u.number;
        double af = a->kind == T_INT ? (double)a->u.integer : a->u.number;
        double cf = c->kind == T_INT ? (double)c->u.integer : c->u.number;
        if (strcmp(op, "+") == 0) return num_result_logical(s->arena, (int64_t)((uint64_t)ai + (uint64_t)ci), af + cf);
        if (strcmp(op, "-") == 0) return num_result_logical(s->arena, (int64_t)((uint64_t)ai - (uint64_t)ci), af - cf);
        if (strcmp(op, "*") == 0) return num_result_logical(s->arena, (int64_t)((uint64_t)ai * (uint64_t)ci), af * cf);
        if (strcmp(op, "/") == 0) {
            if (fabs(cf) < DBL_EPSILON) { set_err(err, 0, "divisão por zero"); return NULL; }
            return t_float(s->arena, af / cf);
        }
        if (strcmp(op, "módulo") == 0 || strcmp(op, "%") == 0) {
            if (ci == 0) { set_err(err, 0, "módulo por zero"); return NULL; }
            return t_int(s->arena, ai % ci);
        }
        if (strcmp(op, "**") == 0) return t_float(s->arena, pow(af, cf));
        set_err(err, 0, "operador aritmético desconhecido %s", op);
        return NULL;
    }
    if (t->kind == T_COMPOUND && t->u.compound.n == 1 && strcmp(t->u.compound.name, "-") == 0) {
        Term *a = eval_num_logical(s, b, t->u.compound.args[0], err);
        if (!a) return NULL;
        if (a->kind == T_INT) return t_int(s->arena, -a->u.integer);
        return t_float(s->arena, -a->u.number);
    }
    StrBuf shown; sb_init(&shown);
    format_term(b, t, &shown);
    set_err(err, 0, "não é um número: %s", shown.data ? shown.data : "");
    sb_free(&shown);
    return NULL;
}

static int num_compare(Term *a, Term *b) {
    double x = a->kind == T_INT ? (double)a->u.integer : a->u.number;
    double y = b->kind == T_INT ? (double)b->u.integer : b->u.number;
    if (x < y) return -1;
    if (x > y) return 1;
    return 0;
}

static bool solve_call_user(Solver *s, const char *name, Term **args, int arity,
                            Term **rest, int nrest, Bind *b, QVar *qv, int nqv, int depth, IrisError *err);
static bool solve_append(Solver *s, Term **args, Term **rest, int nrest,
                         Bind *b, QVar *qv, int nqv, int depth, IrisError *err);

static bool solve_goals(Solver *s, Term **goals, int ngoals, Bind *b, QVar *qv, int nqv, int depth, IrisError *err) {
    if (depth > s->depth_limit) {
        set_err(err, 0, "limite de profundidade de resolução (%d) excedido", s->depth_limit);
        return false;
    }
    if (ngoals == 0) {
        s->solutions++;
        if (nqv == 0) {
            if (!s->printed_yes) { sb_append(&s->out, "isso.\n"); s->printed_yes = true; }
        } else {
            for (int i = 0; i < nqv; i++) {
                if (i) sb_append(&s->out, ", ");
                sb_append(&s->out, qv[i].name);
                sb_append(&s->out, " = ");
                format_term(b, t_var(s->arena, qv[i].id), &s->out);
            }
            sb_append_char(&s->out, '\n');
        }
        return true;
    }
    Term *goal = bind_deref(b, goals[0]);
    Term **rest = goals + 1;
    int nr = ngoals - 1;
    if (goal->kind == T_ATOM) {
        const char *name = goal->u.name;
        if (strcmp(name, "verdadeiro") == 0 || strcmp(name, "isso") == 0)
            return solve_goals(s, rest, nr, b, qv, nqv, depth + 1, err);
        if (strcmp(name, "falso") == 0) return true;
        if (strcmp(name, "nl") == 0) {
            sb_append_char(&s->out, '\n');
            return solve_goals(s, rest, nr, b, qv, nqv, depth + 1, err);
        }
        return solve_call_user(s, name, NULL, 0, rest, nr, b, qv, nqv, depth, err);
    }
    if (goal->kind != T_COMPOUND) {
        StrBuf shown; sb_init(&shown); format_term(b, goal, &shown);
        set_err(err, 0, "meta inválida: %s", shown.data ? shown.data : "");
        sb_free(&shown);
        return false;
    }
    const char *f = goal->u.compound.name;
    Term **args = goal->u.compound.args;
    int ar = goal->u.compound.n;
    if (strcmp(f, "escrever") == 0 && ar == 1) {
        format_raw(b, args[0], &s->out);
        return solve_goals(s, rest, nr, b, qv, nqv, depth + 1, err);
    }
    if (strcmp(f, "nl") == 0 && ar == 0) {
        sb_append_char(&s->out, '\n');
        return solve_goals(s, rest, nr, b, qv, nqv, depth + 1, err);
    }
    if ((strcmp(f, "verdadeiro") == 0 || strcmp(f, "isso") == 0) && ar == 0)
        return solve_goals(s, rest, nr, b, qv, nqv, depth + 1, err);
    if (strcmp(f, "falso") == 0 && ar == 0) return true;
    if (strcmp(f, "=") == 0 && ar == 2) {
        int mark = bind_mark(b);
        bool solved = true;
        if (bind_unify(b, args[0], args[1]))
            solved = solve_goals(s, rest, nr, b, qv, nqv, depth + 1, err);
        bind_undo(b, mark);
        return solved;
    }
    if (strcmp(f, "\\=") == 0 && ar == 2) {
        int mark = bind_mark(b);
        bool ok = bind_unify(b, args[0], args[1]);
        bind_undo(b, mark);
        if (ok) return true;
        return solve_goals(s, rest, nr, b, qv, nqv, depth + 1, err);
    }
    if (strcmp(f, "é") == 0 && ar == 2) {
        int mark = bind_mark(b);
        Term *n = eval_num_logical(s, b, args[1], err);
        if (!n) { bind_undo(b, mark); return false; }
        bool ok = bind_unify(b, args[0], n);
        if (ok && !solve_goals(s, rest, nr, b, qv, nqv, depth + 1, err)) { bind_undo(b, mark); return false; }
        bind_undo(b, mark);
        return true;
    }
    if ((strcmp(f, "=:=") == 0 || strcmp(f, "=\\=") == 0) && ar == 2) {
        Term *a = eval_num_logical(s, b, args[0], err);
        if (!a) return false;
        Term *c = eval_num_logical(s, b, args[1], err);
        if (!c) return false;
        bool eq = num_compare(a, c) == 0;
        bool ok = strcmp(f, "=:=") == 0 ? eq : !eq;
        if (!ok) return true;
        return solve_goals(s, rest, nr, b, qv, nqv, depth + 1, err);
    }
    if ((strcmp(f, ">") == 0 || strcmp(f, "<") == 0 || strcmp(f, ">=") == 0 || strcmp(f, "=<") == 0) && ar == 2) {
        Term *a = eval_num_logical(s, b, args[0], err);
        if (!a) return false;
        Term *c = eval_num_logical(s, b, args[1], err);
        if (!c) return false;
        int cmp = num_compare(a, c);
        bool ok = (strcmp(f, ">") == 0) ? cmp > 0 : (strcmp(f, "<") == 0) ? cmp < 0 :
                  (strcmp(f, ">=") == 0) ? cmp >= 0 : cmp <= 0;
        if (!ok) return true;
        return solve_goals(s, rest, nr, b, qv, nqv, depth + 1, err);
    }
    if (strcmp(f, "membro") == 0 && ar == 2) {
        Term *list = bind_deref(b, args[1]);
        if (list->kind == T_VAR) { set_err(err, 0, "membro/2: a lista não está instanciada"); return false; }
        if (list->kind != T_LIST) { set_err(err, 0, "membro/2: o segundo argumento não é uma lista"); return false; }
        for (int i = 0; i < list->u.list.n; i++) {
            int mark = bind_mark(b);
            bool ok = bind_unify(b, args[0], list->u.list.items[i]);
            if (ok && !solve_goals(s, rest, nr, b, qv, nqv, depth + 1, err)) { bind_undo(b, mark); return false; }
            bind_undo(b, mark);
        }
        if (list->u.list.tail && !term_is_nil(list->u.list.tail)) {
            Term *gargs[2] = {args[0], list->u.list.tail};
            Term *g = t_comp(s->arena, "membro", gargs, 2);
            return solve_prefixed(s, &g, 1, rest, nr, b, qv, nqv, depth + 1, err);
        }
        return true;
    }
    if (strcmp(f, "comprimento") == 0 && ar == 2) {
        Term *first = bind_deref(b, args[0]);
        if (first->kind == T_VAR) {
            Term *n = eval_num_logical(s, b, args[1], err);
            if (!n) return false;
            if (n->kind != T_INT) { set_err(err, 0, "comprimento/2: o comprimento deve ser um inteiro"); return false; }
            if (n->u.integer < 0) { set_err(err, 0, "comprimento/2: comprimento negativo"); return false; }
            int count = (int)n->u.integer;
            int mark = bind_mark(b);
            Term **items = count > 0 ? (Term **)arena_alloc(s->arena, sizeof(Term *) * (size_t)count) : NULL;
            for (int i = 0; i < count; i++) items[i] = t_var(s->arena, bind_fresh(b));
            Term *lst = t_list(s->arena, items, count, NULL);
            bool ok = bind_unify(b, args[0], lst);
            if (ok && !solve_goals(s, rest, nr, b, qv, nqv, depth + 1, err)) { bind_undo(b, mark); return false; }
            bind_undo(b, mark);
            return true;
        }
        if (first->kind != T_LIST) { set_err(err, 0, "comprimento/2: o primeiro argumento não é uma lista"); return false; }
        int count = 0;
        Term *cur = first;
        for (;;) {
            count += cur->u.list.n;
            if (!cur->u.list.tail) break;
            Term *nx = bind_deref(b, cur->u.list.tail);
            if (nx->kind == T_LIST) { cur = nx; continue; }
            set_err(err, 0, "comprimento/2: lista imprópria");
            return false;
        }
        int mark = bind_mark(b);
        bool ok = bind_unify(b, args[1], t_int(s->arena, count));
        if (ok && !solve_goals(s, rest, nr, b, qv, nqv, depth + 1, err)) { bind_undo(b, mark); return false; }
        bind_undo(b, mark);
        return true;
    }
    if (strcmp(f, "anexar") == 0 && ar == 3)
        return solve_append(s, args, rest, nr, b, qv, nqv, depth, err);
    return solve_call_user(s, f, args, ar, rest, nr, b, qv, nqv, depth, err);
}

static bool solve_call_user(Solver *s, const char *name, Term **args, int arity,
                            Term **rest, int nrest, Bind *b, QVar *qv, int nqv, int depth, IrisError *err) {
    if (!db_has_pred(s->db, name, arity)) {
        set_err(err, 0, "predicado desconhecido %s/%d", name, arity);
        return false;
    }
    for (int ci = 0; ci < s->db->n; ci++) {
        Clause *c = s->db->clauses[ci];
        if (!clause_matches(c, name, arity)) continue;
        int mark = bind_mark(b);
        int *map = c->nvars > 0 ? (int *)arena_alloc(s->arena, sizeof(int) * (size_t)c->nvars) : NULL;
        for (int i = 0; i < c->nvars; i++) map[i] = bind_fresh(b);
        Term *ihead = instantiate(s->arena, c->head, map, c->nvars);
        Term **newgoals = NULL;
        int total = c->nbody + nrest;
        if (total > 0) {
            newgoals = (Term **)malloc(sizeof(Term *) * (size_t)total);
            if (!newgoals) { fputs("Iris: sem memória\n", stderr); exit(1); }
            for (int i = 0; i < c->nbody; i++) newgoals[i] = instantiate(s->arena, c->body[i], map, c->nvars);
            if (nrest > 0) memcpy(newgoals + c->nbody, rest, sizeof(Term *) * (size_t)nrest);
        }
        bool unified = true;
        if (ihead->kind == T_COMPOUND) {
            for (int i = 0; i < arity; i++) {
                if (!bind_unify(b, ihead->u.compound.args[i], args[i])) { unified = false; break; }
            }
        }
        bool solved = true;
        if (unified) solved = solve_goals(s, newgoals, total, b, qv, nqv, depth + 1, err);
        free(newgoals);
        bind_undo(b, mark);
        if (!solved) return false;
    }
    return true;
}

static bool solve_append(Solver *s, Term **args, Term **rest, int nrest,
                         Bind *b, QVar *qv, int nqv, int depth, IrisError *err) {
    Arena *a = s->arena;
    Term *left = bind_deref(b, args[0]);
    Term *right = bind_deref(b, args[2]);
    if (left->kind == T_LIST) {
        if (left->u.list.tail) {
            Term *tt = bind_deref(b, left->u.list.tail);
            if (!term_is_nil(tt)) {
                set_err(err, 0, "anexar/3: o primeiro argumento deve ser uma lista própria");
                return false;
            }
        }
        Term *bd = bind_deref(b, args[1]);
        int n1 = left->u.list.n;
        int n2 = 0;
        Term *tail = NULL;
        if (bd->kind == T_LIST) { n2 = bd->u.list.n; tail = bd->u.list.tail; }
        else if (bd->kind == T_VAR) tail = bd;
        else { set_err(err, 0, "anexar/3: o segundo argumento deve ser uma lista"); return false; }
        Term **items = n1 + n2 > 0 ? (Term **)arena_alloc(a, sizeof(Term *) * (size_t)(n1 + n2)) : NULL;
        if (n1) memcpy(items, left->u.list.items, sizeof(Term *) * (size_t)n1);
        if (n2) memcpy(items + n1, bd->u.list.items, sizeof(Term *) * (size_t)n2);
        Term *expected = t_list(a, items, n1 + n2, tail);
        int mark = bind_mark(b);
        bool solved = true;
        if (bind_unify(b, args[2], expected))
            solved = solve_goals(s, rest, nrest, b, qv, nqv, depth + 1, err);
        bind_undo(b, mark);
        return solved;
    }
    if (left->kind == T_VAR) {
        if (right->kind != T_LIST) {
            if (right->kind == T_VAR) { set_err(err, 0, "anexar/3: instanciação insuficiente"); return false; }
            set_err(err, 0, "anexar/3: o terceiro argumento deve ser uma lista própria");
            return false;
        }
        if (right->u.list.tail) {
            set_err(err, 0, "anexar/3: o terceiro argumento deve ser uma lista própria");
            return false;
        }
        int n = right->u.list.n;
        for (int k = 0; k <= n; k++) {
            int mark = bind_mark(b);
            Term *prefix = t_list(a, right->u.list.items, k, NULL);
            Term *suffix = t_list(a, right->u.list.items + k, n - k, NULL);
            bool ok = bind_unify(b, args[0], prefix) && bind_unify(b, args[1], suffix);
            bool solved = true;
            if (ok) solved = solve_goals(s, rest, nrest, b, qv, nqv, depth + 1, err);
            bind_undo(b, mark);
            if (!solved) return false;
        }
        return true;
    }
    set_err(err, 0, "anexar/3: instanciação insuficiente");
    return false;
}

/* ================================================================== */
/* Runtime imperativo                                                 */
/* ================================================================== */

typedef struct Runtime Runtime;
typedef struct Flow { bool returned; Term *value; } Flow;

struct Runtime {
    Arena *arena;
    FunctionDecl **funcs;
    int nfuncs, capfuncs;
    ScopeData *scopes;
    int nscopes, capscopes;
    StrBuf out;
    int depth;
    int depth_limit;
};

static bool runtime_init(Runtime *rt, Arena *a) {
    memset(rt, 0, sizeof(*rt));
    rt->arena = a;
    rt->depth_limit = 800;
    sb_init(&rt->out);
    rt->scopes = (ScopeData *)arena_alloc(a, sizeof(ScopeData) * 8);
    rt->capscopes = 8;
    rt->nscopes = 1;
    memset(&rt->scopes[0], 0, sizeof(ScopeData));
    return true;
}

static bool runtime_register(Runtime *rt, FunctionDecl *f, IrisError *err) {
    for (int i = 0; i < rt->nfuncs; i++) {
        if (rt->funcs[i]->nparams == f->nparams && strcmp(rt->funcs[i]->name, f->name) == 0) {
            set_err(err, f->line, "função '%s/%d' declarada mais de uma vez", f->name, f->nparams);
            return false;
        }
    }
    if (rt->nfuncs == rt->capfuncs) {
        int nc = rt->capfuncs ? rt->capfuncs * 2 : 16;
        FunctionDecl **nf = (FunctionDecl **)arena_grow(rt->arena, rt->funcs,
            sizeof(FunctionDecl *) * (size_t)rt->capfuncs, sizeof(FunctionDecl *) * (size_t)nc);
        if (!nf) return false;
        rt->funcs = nf; rt->capfuncs = nc;
    }
    rt->funcs[rt->nfuncs++] = f;
    return true;
}

static FunctionDecl *runtime_find_func(Runtime *rt, const char *name, int arity) {
    for (int i = 0; i < rt->nfuncs; i++)
        if (rt->funcs[i]->nparams == arity && strcmp(rt->funcs[i]->name, name) == 0) return rt->funcs[i];
    return NULL;
}

static ScopeData *scope_top(Runtime *rt) { return &rt->scopes[rt->nscopes - 1]; }
static Term *scope_lookup(Runtime *rt, const char *name) {
    for (int i = rt->nscopes - 1; i >= 0; i--) {
        ScopeData *s = &rt->scopes[i];
        for (int j = 0; j < s->n; j++) if (strcmp(s->v[j].name, name) == 0) return s->v[j].value;
    }
    return NULL;
}
static bool scope_define(Runtime *rt, const char *name, Term *value) {
    ScopeData *s = scope_top(rt);
    for (int j = 0; j < s->n; j++) {
        if (strcmp(s->v[j].name, name) == 0) { s->v[j].value = value; return true; }
    }
    if (s->n == s->cap) {
        int nc = s->cap ? s->cap * 2 : 8;
        VarSlot *nv = (VarSlot *)arena_grow(rt->arena, s->v, sizeof(VarSlot) * (size_t)s->cap,
                                            sizeof(VarSlot) * (size_t)nc);
        if (!nv) return false;
        s->v = nv; s->cap = nc;
    }
    s->v[s->n].name = arena_strdup(rt->arena, name);
    s->v[s->n].value = value;
    s->n++;
    return true;
}
static bool scope_assign(Runtime *rt, const char *name, Term *value) {
    for (int i = rt->nscopes - 1; i >= 0; i--) {
        ScopeData *s = &rt->scopes[i];
        for (int j = 0; j < s->n; j++) {
            if (strcmp(s->v[j].name, name) == 0) { s->v[j].value = value; return true; }
        }
    }
    return false;
}
static void runtime_push_scope(Runtime *rt) {
    if (rt->nscopes == rt->capscopes) {
        int nc = rt->capscopes * 2;
        ScopeData *ns = (ScopeData *)arena_grow(rt->arena, rt->scopes,
            sizeof(ScopeData) * (size_t)rt->capscopes, sizeof(ScopeData) * (size_t)nc);
        rt->scopes = ns; rt->capscopes = nc;
    }
    memset(&rt->scopes[rt->nscopes], 0, sizeof(ScopeData));
    rt->nscopes++;
}
static void runtime_pop_scope(Runtime *rt) { if (rt->nscopes > 1) rt->nscopes--; }

static Term *bool_to_term(Arena *a, bool v) { return t_atom(a, v ? "verdadeiro" : "falso"); }

static bool truthy(Term *t) {
    if (t->kind == T_ATOM) return strcmp(t->u.name, "verdadeiro") == 0 || strcmp(t->u.name, "isso") == 0;
    if (t->kind == T_INT) return t->u.integer != 0;
    if (t->kind == T_FLOAT) return t->u.number != 0.0;
    if (t->kind == T_STR) return t->u.name[0] != '\0';
    if (t->kind == T_LIST) return t->u.list.n > 0 || t->u.list.tail != NULL;
    return true;
}

static void format_term_runtime(Term *t, StrBuf *out);
static void format_raw_runtime(Term *t, StrBuf *out) {
    if (t->kind == T_STR) sb_append(out, t->u.name);
    else format_term_runtime(t, out);
}
static void format_term_runtime(Term *t, StrBuf *out) {
    switch (t->kind) {
        case T_VAR: sb_appendf(out, "_G%d", t->u.var); break;
        case T_ATOM: sb_append(out, t->u.name); break;
        case T_INT: sb_appendf(out, "%lld", (long long)t->u.integer); break;
        case T_FLOAT: { char b[64]; fmt_num(b, sizeof(b), t->u.number); sb_append(out, b); break; }
        case T_STR: sb_append_char(out, '"'); escape_append(out, t->u.name); sb_append_char(out, '"'); break;
        case T_COMPOUND:
            sb_append(out, t->u.compound.name); sb_append_char(out, '(');
            for (int i = 0; i < t->u.compound.n; i++) {
                if (i) sb_append(out, ", ");
                format_term_runtime(t->u.compound.args[i], out);
            }
            sb_append_char(out, ')'); break;
        case T_LIST: {
            sb_append_char(out, '[');
            bool first = true;
            for (int i = 0; i < t->u.list.n; i++) {
                if (!first) sb_append(out, ", ");
                format_term_runtime(t->u.list.items[i], out); first = false;
            }
            Term *tail = t->u.list.tail;
            while (tail) {
                if (tail->kind == T_LIST) {
                    for (int i = 0; i < tail->u.list.n; i++) {
                        if (!first) sb_append(out, ", ");
                        format_term_runtime(tail->u.list.items[i], out); first = false;
                    }
                    tail = tail->u.list.tail;
                } else {
                    if (!first) sb_append(out, ", ");
                    sb_append_char(out, '|'); format_term_runtime(tail, out); break;
                }
            }
            sb_append_char(out, ']'); break;
        }
    }
}
static bool numeric_value(Term *t, int64_t *iv, double *fv, bool *isfloat) {
    if (t->kind == T_INT) { *iv = t->u.integer; *fv = (double)t->u.integer; *isfloat = false; return true; }
    if (t->kind == T_FLOAT) { *iv = (int64_t)t->u.number; *fv = t->u.number; *isfloat = true; return true; }
    return false;
}
static bool numeric_equal_rt(Term *l, Term *r) {
    int64_t li, ri; double lf, rf; bool lfl, rfl;
    if (!numeric_value(l, &li, &lf, &lfl) || !numeric_value(r, &ri, &rf, &rfl)) return false;
    return fabs(lf - rf) < DBL_EPSILON;
}
static bool values_equal(Term *l, Term *r) {
    if ((l->kind == T_INT || l->kind == T_FLOAT) && (r->kind == T_INT || r->kind == T_FLOAT))
        return numeric_equal_rt(l, r);
    if (l->kind != r->kind) return false;
    switch (l->kind) {
        case T_STR: case T_ATOM: return strcmp(l->u.name, r->u.name) == 0;
        case T_COMPOUND:
            if (l->u.compound.n != r->u.compound.n || strcmp(l->u.compound.name, r->u.compound.name) != 0) return false;
            for (int i = 0; i < l->u.compound.n; i++) if (!values_equal(l->u.compound.args[i], r->u.compound.args[i])) return false;
            return true;
        case T_LIST:
            if (l->u.list.n != r->u.list.n) return false;
            for (int i = 0; i < l->u.list.n; i++) if (!values_equal(l->u.list.items[i], r->u.list.items[i])) return false;
            if (!l->u.list.tail && !r->u.list.tail) return true;
            if (l->u.list.tail && r->u.list.tail) return values_equal(l->u.list.tail, r->u.list.tail);
            return false;
        case T_INT: case T_FLOAT: return false; /* tratado acima */
        case T_VAR: return l->u.var == r->u.var;
    }
    return false;
}
static int compare_values(Term *l, Term *r, bool *ok) {
    int64_t li, ri; double lf, rf; bool lfl, rfl;
    if (numeric_value(l, &li, &lf, &lfl) && numeric_value(r, &ri, &rf, &rfl)) {
        if (isnan(lf) || isnan(rf)) { *ok = false; return 0; }
        *ok = true; return lf < rf ? -1 : lf > rf ? 1 : 0;
    }
    if ((l->kind == T_STR && r->kind == T_STR) || (l->kind == T_ATOM && r->kind == T_ATOM)) {
        *ok = true; int c = strcmp(l->u.name, r->u.name); return c < 0 ? -1 : c > 0 ? 1 : 0;
    }
    *ok = false; return 0;
}

static bool eval_expr(Runtime *rt, Term *t, int line, Term **out, IrisError *err);
static bool eval_args(Runtime *rt, Term **args, int n, int line, Term ***out, IrisError *err);
static bool exec_block(Runtime *rt, Stmt **stmts, int n, Flow *flow, IrisError *err);

static bool eval_path(Runtime *rt, Term *t, int line, const char **out, IrisError *err) {
    Term *v = NULL;
    if (!eval_expr(rt, t, line, &v, err)) return false;
    if (v->kind == T_STR || v->kind == T_ATOM) { *out = v->u.name; return true; }
    StrBuf shown; sb_init(&shown); format_raw_runtime(v, &shown);
    set_err(err, line, "o caminho deve ser texto, recebeu %s", shown.data ? shown.data : "");
    sb_free(&shown);
    return false;
}
static bool eval_text(Runtime *rt, Term *t, int line, const char **out, IrisError *err) {
    Term *v = NULL;
    if (!eval_expr(rt, t, line, &v, err)) return false;
    if (v->kind == T_STR || v->kind == T_ATOM) { *out = v->u.name; return true; }
    StrBuf shown; sb_init(&shown); format_raw_runtime(v, &shown);
    set_err(err, line, "esperava texto, recebeu %s", shown.data ? shown.data : "");
    sb_free(&shown);
    return false;
}

static bool call_function(Runtime *rt, FunctionDecl *decl, Term **args, int nargs, int line, Term **out, IrisError *err) {
    if (rt->depth >= rt->depth_limit) {
        set_err(err, line, "limite de recursão de funções (%d) excedido", rt->depth_limit);
        return false;
    }
    Term **vals = NULL;
    if (!eval_args(rt, args, nargs, line, &vals, err)) return false;
    runtime_push_scope(rt);
    for (int i = 0; i < nargs; i++) scope_define(rt, decl->params[i], vals[i]);
    rt->depth++;
    Flow flow = {false, NULL};
    bool ok = exec_block(rt, decl->body, decl->nbody, &flow, err);
    rt->depth--;
    runtime_pop_scope(rt);
    free(vals);
    if (!ok) return false;
    if (!flow.returned) {
        set_err(err, decl->line, "função '%s' terminou sem 'retornar'", decl->name);
        return false;
    }
    *out = flow.value;
    return true;
}

static bool eval_arithmetic_rt(Runtime *rt, const char *op, Term *left, Term *right, int line, Term **out, IrisError *err) {
    int64_t li, ri; double lf, rf; bool lfl, rfl;
    if (!numeric_value(left, &li, &lf, &lfl)) {
        StrBuf shown; sb_init(&shown); format_raw_runtime(left, &shown);
        set_err(err, line, "'%s' exige números, recebeu %s", op, shown.data ? shown.data : ""); sb_free(&shown); return false;
    }
    if (!numeric_value(right, &ri, &rf, &rfl)) {
        StrBuf shown; sb_init(&shown); format_raw_runtime(right, &shown);
        set_err(err, line, "'%s' exige números, recebeu %s", op, shown.data ? shown.data : ""); sb_free(&shown); return false;
    }
    bool both_int = !lfl && !rfl;
    if (strcmp(op, "+") == 0) { *out = both_int ? t_int(rt->arena, (int64_t)((uint64_t)li + (uint64_t)ri)) : t_float(rt->arena, lf + rf); return true; }
    if (strcmp(op, "-") == 0) { *out = both_int ? t_int(rt->arena, (int64_t)((uint64_t)li - (uint64_t)ri)) : t_float(rt->arena, lf - rf); return true; }
    if (strcmp(op, "*") == 0) { *out = both_int ? t_int(rt->arena, (int64_t)((uint64_t)li * (uint64_t)ri)) : t_float(rt->arena, lf * rf); return true; }
    if (strcmp(op, "/") == 0) {
        if (fabs(rf) < DBL_EPSILON) { set_err(err, line, "divisão por zero"); return false; }
        *out = t_float(rt->arena, lf / rf); return true;
    }
    if (strcmp(op, "módulo") == 0 || strcmp(op, "%") == 0) {
        if (!both_int) { set_err(err, line, "'módulo' exige inteiros"); return false; }
        if (ri == 0) { set_err(err, line, "módulo por zero"); return false; }
        *out = t_int(rt->arena, li % ri); return true;
    }
    if (strcmp(op, "**") == 0) { *out = t_float(rt->arena, pow(lf, rf)); return true; }
    set_err(err, line, "operador aritmético desconhecido %s", op);
    return false;
}

static bool maybe_write_file(const char *path, const char *content, size_t len, char *errbuf, size_t errlen) {
    FILE *f = fopen(path, "wb");
    if (!f) { snprintf(errbuf, errlen, "%s", strerror(errno)); return false; }
    bool ok = len == 0 || fwrite(content, 1, len, f) == len;
    if (ok && fclose(f) != 0) { snprintf(errbuf, errlen, "%s", strerror(errno)); return false; }
    if (!ok) { snprintf(errbuf, errlen, "%s", strerror(errno)); fclose(f); return false; }
    return true;
}

static bool eval_args(Runtime *rt, Term **args, int n, int line, Term ***out, IrisError *err) {
    Term **vals = n > 0 ? (Term **)malloc(sizeof(Term *) * (size_t)n) : NULL;
    for (int i = 0; i < n; i++) {
        if (!eval_expr(rt, args[i], line, &vals[i], err)) { free(vals); return false; }
    }
    *out = vals;
    return true;
}

static bool eval_compound(Runtime *rt, Term *t, int line, Term **out, IrisError *err) {
    Arena *a = rt->arena;
    const char *name = t->u.compound.name;
    Term **args = t->u.compound.args;
    int n = t->u.compound.n;
    if (strcmp(name, "e") == 0 && n == 2) {
        Term *lv = NULL, *rv = NULL;
        if (!eval_expr(rt, args[0], line, &lv, err)) return false;
        if (!truthy(lv)) { *out = bool_to_term(a, false); return true; }
        if (!eval_expr(rt, args[1], line, &rv, err)) return false;
        *out = bool_to_term(a, truthy(rv)); return true;
    }
    if (strcmp(name, "ou") == 0 && n == 2) {
        Term *lv = NULL, *rv = NULL;
        if (!eval_expr(rt, args[0], line, &lv, err)) return false;
        if (truthy(lv)) { *out = bool_to_term(a, true); return true; }
        if (!eval_expr(rt, args[1], line, &rv, err)) return false;
        *out = bool_to_term(a, truthy(rv)); return true;
    }
    if (strcmp(name, "não") == 0 && n == 1) {
        Term *v = NULL; if (!eval_expr(rt, args[0], line, &v, err)) return false;
        *out = bool_to_term(a, !truthy(v)); return true;
    }
    if (strcmp(name, "=") == 0 && n == 2) {
        Term *l = NULL, *r = NULL;
        if (!eval_expr(rt, args[0], line, &l, err) || !eval_expr(rt, args[1], line, &r, err)) return false;
        *out = bool_to_term(a, values_equal(l, r)); return true;
    }
    if ((strcmp(name, "=:=") == 0 || strcmp(name, "=\\=") == 0) && n == 2) {
        Term *l = NULL, *r = NULL;
        if (!eval_expr(rt, args[0], line, &l, err) || !eval_expr(rt, args[1], line, &r, err)) return false;
        int64_t li, ri; double lf, rf; bool lfl, rfl;
        bool ln = numeric_value(l, &li, &lf, &lfl), rn = numeric_value(r, &ri, &rf, &rfl);
        if (!ln || !rn) {
            StrBuf ls, rs; sb_init(&ls); sb_init(&rs); format_raw_runtime(l, &ls); format_raw_runtime(r, &rs);
            set_err(err, line, "'%s' exige números, recebeu %s e %s", name, ls.data ? ls.data : "", rs.data ? rs.data : "");
            sb_free(&ls); sb_free(&rs); return false;
        }
        bool eq = fabs(lf - rf) < DBL_EPSILON;
        *out = bool_to_term(a, strcmp(name, "=:=") == 0 ? eq : !eq); return true;
    }
    if ((strcmp(name, "<") == 0 || strcmp(name, ">") == 0 || strcmp(name, ">=") == 0 || strcmp(name, "=<") == 0) && n == 2) {
        Term *l = NULL, *r = NULL;
        if (!eval_expr(rt, args[0], line, &l, err) || !eval_expr(rt, args[1], line, &r, err)) return false;
        bool ok = false; int cmp = compare_values(l, r, &ok);
        if (!ok) {
            StrBuf ls, rs; sb_init(&ls); sb_init(&rs); format_raw_runtime(l, &ls); format_raw_runtime(r, &rs);
            set_err(err, line, "'%s' não compara %s com %s", name, ls.data ? ls.data : "", rs.data ? rs.data : "");
            sb_free(&ls); sb_free(&rs); return false;
        }
        bool res = strcmp(name, "<") == 0 ? cmp < 0 : strcmp(name, ">") == 0 ? cmp > 0 :
                   strcmp(name, ">=") == 0 ? cmp >= 0 : cmp <= 0;
        *out = bool_to_term(a, res); return true;
    }
    if ((strcmp(name, "+") == 0 || strcmp(name, "-") == 0 || strcmp(name, "*") == 0 || strcmp(name, "/") == 0 ||
         strcmp(name, "módulo") == 0 || strcmp(name, "%") == 0 || strcmp(name, "**") == 0) && n == 2) {
        Term *l = NULL, *r = NULL;
        if (!eval_expr(rt, args[0], line, &l, err) || !eval_expr(rt, args[1], line, &r, err)) return false;
        return eval_arithmetic_rt(rt, name, l, r, line, out, err);
    }
    if (strcmp(name, "-") == 0 && n == 1) {
        Term *v = NULL; if (!eval_expr(rt, args[0], line, &v, err)) return false;
        int64_t iv; double fv; bool isf;
        if (!numeric_value(v, &iv, &fv, &isf)) {
            StrBuf shown; sb_init(&shown); format_raw_runtime(v, &shown);
            set_err(err, line, "'-' exige um número, recebeu %s", shown.data ? shown.data : "");
            sb_free(&shown); return false;
        }
        *out = isf ? t_float(a, -fv) : t_int(a, -iv); return true;
    }
    if (strcmp(name, "ler_ficheiro") == 0 && n == 1) {
        const char *path = NULL; if (!eval_path(rt, args[0], line, &path, err)) return false;
        char *data = NULL; size_t len = 0, elen = 512; char ebuf[512];
        if (!read_file_bytes(path, &data, &len, ebuf, elen)) {
            set_err(err, line, "não é possível ler \"%s\": %s", path, ebuf); return false;
        }
        if (!utf8_valid(data, len)) {
            free(data); set_err(err, line, "não é possível ler \"%s\": conteúdo não é UTF-8 válido", path); return false;
        }
        *out = t_str(a, arena_strndup(a, data, len));
        free(data); return true;
    }
    if (strcmp(name, "gravar_ficheiro") == 0 && n == 2) {
        const char *path = NULL; if (!eval_path(rt, args[0], line, &path, err)) return false;
        Term *content = NULL; if (!eval_expr(rt, args[1], line, &content, err)) return false;
        StrBuf text; sb_init(&text); format_raw_runtime(content, &text);
        char ebuf[512]; bool ok = maybe_write_file(path, text.data ? text.data : "", text.len, ebuf, sizeof(ebuf));
        sb_free(&text);
        if (!ok) { set_err(err, line, "não é possível gravar \"%s\": %s", path, ebuf); return false; }
        *out = t_atom(a, "verdadeiro"); return true;
    }
    if (strcmp(name, "existe_ficheiro") == 0 && n == 1) {
        const char *path = NULL; if (!eval_path(rt, args[0], line, &path, err)) return false;
        struct stat st;
        *out = bool_to_term(a, stat(path, &st) == 0 && S_ISREG(st.st_mode)); return true;
    }
    if (strcmp(name, "comprimento") == 0 && n == 1) {
        Term *v = NULL; if (!eval_expr(rt, args[0], line, &v, err)) return false;
        if (v->kind == T_STR) { *out = t_int(a, (int64_t)utf8_count(v->u.name)); return true; }
        if (v->kind == T_LIST) {
            int count = 0; Term *cur = v;
            for (;;) {
                count += cur->u.list.n;
                if (!cur->u.list.tail) break;
                if (cur->u.list.tail->kind != T_LIST) { set_err(err, line, "comprimento de lista imprópria"); return false; }
                cur = cur->u.list.tail;
            }
            *out = t_int(a, count); return true;
        }
        StrBuf shown; sb_init(&shown); format_raw_runtime(v, &shown);
        set_err(err, line, "'comprimento' exige texto ou lista, recebeu %s", shown.data ? shown.data : "");
        sb_free(&shown); return false;
    }
    if (strcmp(name, "concatenar") == 0 && n == 2) {
        Term *l = NULL, *r = NULL;
        if (!eval_expr(rt, args[0], line, &l, err) || !eval_expr(rt, args[1], line, &r, err)) return false;
        StrBuf b; sb_init(&b); format_raw_runtime(l, &b); format_raw_runtime(r, &b);
        *out = t_str(a, b.data ? b.data : ""); sb_free(&b); return true;
    }
    if (strcmp(name, "texto") == 0 && n == 1) {
        Term *v = NULL; if (!eval_expr(rt, args[0], line, &v, err)) return false;
        StrBuf b; sb_init(&b); format_raw_runtime(v, &b);
        *out = t_str(a, b.data ? b.data : ""); sb_free(&b); return true;
    }
    if (strcmp(name, "aparar") == 0 && n == 1) {
        const char *text = NULL; if (!eval_text(rt, args[0], line, &text, err)) return false;
        *out = t_str(a, utf8_trim_dup(a, text)); return true;
    }
    if (strcmp(name, "dividir") == 0 && n == 2) {
        const char *text = NULL, *sep = NULL;
        if (!eval_text(rt, args[0], line, &text, err) || !eval_text(rt, args[1], line, &sep, err)) return false;
        if (sep[0] == '\0') { set_err(err, line, "'dividir' exige um separador não vazio"); return false; }
        size_t seplen = strlen(sep);
        Term **parts = NULL; int np = 0, cap = 0;
        const char *p = text;
        for (;;) {
            const char *found = strstr(p, sep);
            size_t len = found ? (size_t)(found - p) : strlen(p);
            if (!termvec_push(a, &parts, &np, &cap, t_str(a, arena_strndup(a, p, len)))) return false;
            if (!found) break;
            p = found + seplen;
        }
        *out = t_list(a, parts, np, NULL); return true;
    }
    FunctionDecl *f = runtime_find_func(rt, name, n);
    if (f) return call_function(rt, f, args, n, line, out, err);
    set_err(err, line, "função desconhecida %s/%d", name, n);
    return false;
}

static bool eval_expr(Runtime *rt, Term *t, int line, Term **out, IrisError *err) {
    Arena *a = rt->arena;
    switch (t->kind) {
        case T_VAR:
            set_err(err, line, "variável lógica _G%d não pode ser usada no bloco imperativo; use 'seja' com um nome minúsculo", t->u.var);
            return false;
        case T_ATOM: {
            if (strcmp(t->u.name, "verdadeiro") == 0 || strcmp(t->u.name, "falso") == 0) {
                *out = t_atom(a, t->u.name); return true;
            }
            Term *v = scope_lookup(rt, t->u.name);
            *out = v ? v : t_atom(a, t->u.name);
            return true;
        }
        case T_INT: case T_FLOAT: case T_STR: *out = t; return true;
        case T_LIST: {
            Term **vals = NULL;
            if (!eval_args(rt, t->u.list.items, t->u.list.n, line, &vals, err)) return false;
            Term **items = NULL;
            if (t->u.list.n > 0) {
                items = (Term **)arena_alloc(a, sizeof(Term *) * (size_t)t->u.list.n);
                memcpy(items, vals, sizeof(Term *) * (size_t)t->u.list.n);
            }
            free(vals);
            Term *tail = NULL;
            if (t->u.list.tail && !eval_expr(rt, t->u.list.tail, line, &tail, err)) return false;
            *out = t_list(a, items, t->u.list.n, tail); return true;
        }
        case T_COMPOUND: return eval_compound(rt, t, line, out, err);
    }
    return false;
}

static bool exec_block(Runtime *rt, Stmt **stmts, int n, Flow *flow, IrisError *err) {
    flow->returned = false; flow->value = NULL;
    for (int i = 0; i < n; i++) {
        Stmt *s = stmts[i];
        if (s->kind == S_LET) {
            Term *v = NULL;
            if (!eval_expr(rt, s->value, s->line, &v, err)) return false;
            scope_define(rt, s->name, v);
        } else if (s->kind == S_ASSIGN) {
            Term *v = NULL;
            if (!eval_expr(rt, s->value, s->line, &v, err)) return false;
            if (!scope_assign(rt, s->name, v)) {
                set_err(err, s->line, "variável '%s' não declarada; use 'seja'", s->name); return false;
            }
        } else if (s->kind == S_PRINT || s->kind == S_PRINTLINE) {
            Term **vals = NULL;
            if (!eval_args(rt, s->args, s->nargs, s->line, &vals, err)) return false;
            for (int j = 0; j < s->nargs; j++) format_raw_runtime(vals[j], &rt->out);
            free(vals);
            if (s->kind == S_PRINTLINE) sb_append_char(&rt->out, '\n');
        } else if (s->kind == S_NEWLINE) {
            sb_append_char(&rt->out, '\n');
        } else if (s->kind == S_IF) {
            Term *cond = NULL;
            if (!eval_expr(rt, s->cond, s->line, &cond, err)) return false;
            StmtVec *branch = truthy(cond) ? &s->then_block : &s->else_block;
            Flow sub = {false, NULL};
            if (!exec_block(rt, branch->v, branch->n, &sub, err)) return false;
            if (sub.returned) { *flow = sub; return true; }
        } else if (s->kind == S_WHILE) {
            long long iterations = 0;
            for (;;) {
                Term *cond = NULL;
                if (!eval_expr(rt, s->cond, s->line, &cond, err)) return false;
                if (!truthy(cond)) break;
                iterations++;
                if (iterations > 1000000) {
                    set_err(err, s->line, "limite de iterações do 'enquanto' (1000000) excedido"); return false;
                }
                Flow sub = {false, NULL};
                if (!exec_block(rt, s->body.v, s->body.n, &sub, err)) return false;
                if (sub.returned) { *flow = sub; return true; }
            }
        } else if (s->kind == S_RETURN) {
            Term *v = NULL;
            if (!eval_expr(rt, s->value, s->line, &v, err)) return false;
            flow->returned = true; flow->value = v; return true;
        } else if (s->kind == S_EXPR) {
            Term *v = NULL;
            if (!eval_expr(rt, s->value, s->line, &v, err)) return false;
        }
    }
    return true;
}

/* ================================================================== */
/* Orquestração e API pública                                         */
/* ================================================================== */

static void append_exec_error(StrBuf *out, int line, const char *msg) {
    if (line <= 0) line = 1;
    sb_appendf(out, "Erro Iris [linha %d]: %s\n", line, msg);
}

static void runtime_take_output(Runtime *rt, StrBuf *out) {
    if (rt->out.len > 0) sb_append_n(out, rt->out.data, rt->out.len);
    rt->out.len = 0;
    if (rt->out.data) rt->out.data[0] = '\0';
}

static int execute_program(const char *src, char **output) {
    Arena *a = arena_new();
    StrBuf out; sb_init(&out);
    IrisError err; memset(&err, 0, sizeof(err));
    TokVec toks; memset(&toks, 0, sizeof(toks));
    if (!lex_source(src, a, &toks, &err)) {
        append_exec_error(&out, err.line, err.msg);
        *output = sb_take(&out);
        arena_free(a);
        return 1;
    }
    Parser parser; memset(&parser, 0, sizeof(parser));
    parser.a = a; parser.toks = toks.v; parser.ntoks = toks.n; parser.err = &err;
    ItemVec items; memset(&items, 0, sizeof(items));
    if (!parse_program(&parser, &items)) {
        append_exec_error(&out, err.line, err.msg);
        *output = sb_take(&out);
        arena_free(a);
        return 1;
    }
    Database db; memset(&db, 0, sizeof(db));
    Runtime rt;
    runtime_init(&rt, a);
    int status = 0;
    for (int i = 0; i < items.n; i++) {
        Item *it = items.v[i];
        if (it->kind == I_CLAUSE) {
            if (!db_push(&db, &it->u.clause)) { fputs("Iris: sem memória\n", stderr); exit(1); }
        } else if (it->kind == I_FUNCTION) {
            if (!runtime_register(&rt, &it->u.function, &err)) {
                append_exec_error(&out, err.line, err.msg);
                status = 1; goto done;
            }
        }
    }
    for (int i = 0; i < items.n; i++) {
        Item *it = items.v[i];
        if (it->kind == I_QUERY) {
            Query *q = &it->u.query;
            Bind b; bind_init(&b, a);
            int *map = q->nvars > 0 ? (int *)arena_alloc(a, sizeof(int) * (size_t)q->nvars) : NULL;
            for (int j = 0; j < q->nvars; j++) map[j] = bind_fresh(&b);
            QVar *qv = q->nvar_entries > 0 ? (QVar *)arena_alloc(a, sizeof(QVar) * (size_t)q->nvar_entries) : NULL;
            for (int j = 0; j < q->nvar_entries; j++) {
                qv[j].name = q->vars[j];
                qv[j].id = map[q->ids[j]];
            }
            Term **goals = q->ngoals > 0 ? (Term **)arena_alloc(a, sizeof(Term *) * (size_t)q->ngoals) : NULL;
            for (int j = 0; j < q->ngoals; j++) goals[j] = instantiate(a, q->goals[j], map, q->nvars);
            Solver sol; memset(&sol, 0, sizeof(sol));
            sol.db = &db; sol.arena = a; sb_init(&sol.out); sol.depth_limit = 4000;
            err.line = 0; err.msg[0] = '\0';
            bool ok = solve_goals(&sol, goals, q->ngoals, &b, qv, q->nvar_entries, 0, &err);
            if (!ok) {
                if (sol.out.len > 0) sb_append_n(&out, sol.out.data, sol.out.len);
                append_exec_error(&out, q->line, err.msg);
                sb_free(&sol.out); bind_free(&b); status = 1; goto done;
            }
            if (sol.solutions == 0) sb_append(&out, "não.\n");
            if (sol.out.len > 0) sb_append_n(&out, sol.out.data, sol.out.len);
            sb_free(&sol.out);
            bind_free(&b);
        } else if (it->kind == I_MAIN) {
            Flow flow = {false, NULL};
            err.line = 0; err.msg[0] = '\0';
            bool ok = exec_block(&rt, it->u.main.body, it->u.main.nbody, &flow, &err);
            runtime_take_output(&rt, &out);
            if (!ok) {
                append_exec_error(&out, err.line ? err.line : 1, err.msg); status = 1; goto done;
            }
            if (flow.returned) {
                append_exec_error(&out, it->u.main.line, "retornar fora de uma função");
                status = 1; goto done;
            }
        }
    }
done:
    sb_free(&rt.out);
    free(db.clauses);
    *output = sb_take(&out);
    arena_free(a);
    return status;
}

int iris_execute(const char *src, char **output) {
    return execute_program(src, output);
}
