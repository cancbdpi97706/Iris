/* Interface TUI da Iris: modelo Tela -> grelha de caracteres -> ANSI. */
#include "iris.h"
#include "ui.h"
#include "resources.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <wctype.h>

/* ------------------------------------------------------------------ */
/* Pequenos apoios de texto                                            */
/* ------------------------------------------------------------------ */

static char *heap_printf(const char *fmt, ...) {
    va_list ap, cp;
    va_start(ap, fmt); va_copy(cp, ap);
    int n = vsnprintf(NULL, 0, fmt, cp);
    va_end(cp);
    if (n < 0) { va_end(ap); return NULL; }
    char *p = (char *)malloc((size_t)n + 1);
    if (p) vsnprintf(p, (size_t)n + 1, fmt, ap);
    va_end(ap);
    return p;
}

static char *heap_strdup(const char *s) {
    if (!s) s = "";
    size_t n = strlen(s) + 1;
    char *p = (char *)malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

static void replace_str(char **slot, const char *value) {
    char *p = value ? heap_strdup(value) : NULL;
    free(*slot);
    *slot = p;
}

static int line_count(const char *s) {
    if (!s || !*s) return 0;
    int n = 0; size_t len = strlen(s);
    for (size_t i = 0; i < len; i++) if (s[i] == '\n') n++;
    if (s[len - 1] != '\n') n++;
    return n;
}

static char *trim_trailing_newlines(const char *s) {
    size_t n = strlen(s);
    while (n > 0 && s[n - 1] == '\n') n--;
    char *p = (char *)malloc(n + 1);
    if (!p) return NULL;
    memcpy(p, s, n); p[n] = '\0';
    return p;
}

static bool contains_binding(const char *s) { return strstr(s, " = ") != NULL; }

static void free_solutions(char ***sol, int *n) {
    if (!*sol) { *n = 0; return; }
    for (int i = 0; i < *n; i++) free((*sol)[i]);
    free(*sol);
    *sol = NULL; *n = 0;
}

static bool add_solution_string(char ***sol, int *n, int *cap, const char *s) {
    if (*n == *cap) {
        int nc = *cap ? *cap * 2 : 8;
        char **nv = (char **)realloc(*sol, sizeof(char *) * (size_t)nc);
        if (!nv) return false;
        *sol = nv; *cap = nc;
    }
    (*sol)[(*n)++] = heap_strdup(s);
    return true;
}

/* Extrai as linhas de solução usadas pelos painéis TUI e gráfico. */
static void derive_solutions(const char *trimmed, bool is_error, char ***out, int *outn) {
    free_solutions(out, outn);
    if (is_error) return;
    int cap = 0;
    const char *p = trimmed;
    while (*p) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        size_t start = 0;
        size_t tlen = utf8_trim_len(p, len, &start);
        if (tlen > 0) {
            char *line = (char *)malloc(tlen + 1);
            if (line) {
                memcpy(line, p + start, tlen); line[tlen] = '\0';
                if (contains_binding(line) || strcmp(line, "isso.") == 0 || strcmp(line, "não.") == 0)
                    add_solution_string(out, outn, &cap, line);
                free(line);
            }
        }
        if (!nl) break;
        p = nl + 1;
    }
}

static size_t utf8_prefix_bytes(const char *s, int max_chars) {
    size_t off = 0; int k = 0;
    while (s[off] && k < max_chars) {
        uint32_t cp; off += utf8_decode(s + off, &cp); k++;
    }
    return off;
}

/* ------------------------------------------------------------------ */
/* Ui: carregar Tela                                                   */
/* ------------------------------------------------------------------ */

static TArg *nth_arg(TNode *n, size_t i) { return i < n->nargs ? &n->args[i] : NULL; }
static const char *arg_text_ui(TNode *n, size_t i) {
    TArg *a = nth_arg(n, i);
    return a && a->kind == TARG_TEXT && a->s ? a->s : "";
}
static const char *arg_id_ui(TNode *n, size_t i) {
    TArg *a = nth_arg(n, i);
    return a && a->kind == TARG_ID && a->s ? a->s : "";
}
static int64_t arg_int_ui(TNode *n, size_t i, int64_t def) {
    TArg *a = nth_arg(n, i);
    return a && a->kind == TARG_INT ? a->i : def;
}

typedef struct { char *id; char *view; } Layer;

static Ui *ui_from_root(Arena *a, TNode *root) {
    Ui *ui = (Ui *)calloc(1, sizeof(Ui));
    if (!ui) return NULL;
    ui->arena = a;
    ui->width = (int)arg_int_ui(root, 0, 80);
    ui->height = (int)arg_int_ui(root, 1, 24);
    if (ui->width <= 0) ui->width = 80;
    if (ui->height <= 0) ui->height = 24;
    size_t cap = root->nchildren ? root->nchildren : 1;
    ui->themes = (UiTheme *)arena_calloc(a, cap, sizeof(UiTheme));
    ui->views = (UiView *)arena_calloc(a, cap, sizeof(UiView));
    ui->examples = (UiExample *)arena_calloc(a, cap, sizeof(UiExample));
    ui->docs = (UiDoc *)arena_calloc(a, cap, sizeof(UiDoc));
    ui->grammar = (UiPair *)arena_calloc(a, cap, sizeof(UiPair));
    ui->commands = (UiPair *)arena_calloc(a, cap, sizeof(UiPair));
    ui->nodes = (TNode **)arena_calloc(a, cap, sizeof(TNode *));
    Layer *layers = (Layer *)arena_calloc(a, cap, sizeof(Layer)); int nlayers = 0;
    for (size_t i = 0; i < root->nchildren; i++) {
        TNode *n = root->children[i];
        if (strcmp(n->kind, "tema") == 0) {
            TArg *arg = nth_arg(n, 0);
            ui->themes[ui->nthemes++] = (UiTheme){n->id, arg ? arg->color : (Rgb){0, 0, 0}};
        } else if (strcmp(n->kind, "vista") == 0) {
            ui->views[ui->nviews++] = (UiView){n->id, (char *)arg_text_ui(n, 0)};
        } else if (strcmp(n->kind, "camada") == 0) {
            layers[nlayers++] = (Layer){n->id, (char *)arg_id_ui(n, 0)};
        } else if (strcmp(n->kind, "exemplo") == 0) {
            ui->examples[ui->nexamples++] = (UiExample){n->id, (int)arg_int_ui(n, 0, 1),
                (char *)arg_text_ui(n, 1), (char *)arg_text_ui(n, 2)};
        } else if (strcmp(n->kind, "documento") == 0) {
            ui->docs[ui->ndocs++] = (UiDoc){(char *)arg_id_ui(n, 0), (char *)arg_text_ui(n, 1)};
        } else if (strcmp(n->kind, "linha") == 0) {
            ui->grammar[ui->ngrammar++] = (UiPair){(char *)arg_text_ui(n, 0), (char *)arg_text_ui(n, 1)};
        } else if (strcmp(n->kind, "comando") == 0) {
            ui->commands[ui->ncommands++] = (UiPair){(char *)arg_text_ui(n, 0), (char *)arg_text_ui(n, 1)};
        } else {
            ui->nodes[ui->nnodes++] = n;
        }
    }
    ui->default_view = ui->nviews > 0 ? ui->views[0].id : arena_strdup(a, "sonda");
    for (int i = 0; i < ui->nnodes; i++) {
        TNode *n = ui->nodes[i];
        const char *view = ui->default_view;
        for (int k = nlayers - 1; k >= 0; k--) {
            if (strcmp(layers[k].id, n->id) == 0) { view = layers[k].view; break; }
        }
        n->view = arena_strdup(a, view);
    }
    return ui;
}

static char *format_tela_error(TelaError *e) {
    return heap_printf("Erro Tela [linha %d, coluna %d]: %s", e->line, e->column, e->msg);
}

Ui *ui_load_tela(const char *src, char **errmsg) {
    Arena *a = arena_new();
    TNode *root = NULL; TelaError e; memset(&e, 0, sizeof(e));
    if (!tela_compile(src, a, &root, &e)) {
        if (errmsg) *errmsg = format_tela_error(&e);
        arena_free(a);
        return NULL;
    }
    Ui *ui = ui_from_root(a, root);
    if (!ui) { if (errmsg) *errmsg = heap_strdup("sem memória"); arena_free(a); }
    return ui;
}

Ui *ui_load_default(char **errmsg) {
    return ui_load_tela((const char *)IRIS_RES_TERMINAL_TELA, errmsg);
}

void ui_free(Ui *ui) {
    if (!ui) return;
    arena_free(ui->arena);
    free(ui);
}

Rgb ui_theme(const Ui *ui, const char *name) {
    for (int i = 0; i < ui->nthemes; i++) if (strcmp(ui->themes[i].name, name) == 0) return ui->themes[i].rgb;
    return (Rgb){0, 0, 0};
}
const char *ui_view_label(const Ui *ui, const char *id) {
    for (int i = 0; i < ui->nviews; i++) if (strcmp(ui->views[i].id, id) == 0) return ui->views[i].label;
    return id;
}

bool ui_source_for_example(const char *key, const char **text, size_t *len) {
    const unsigned char *data = NULL; size_t n = 0;
    if (strcmp(key, "familia") == 0) { data = IRIS_RES_FAMILY_IRS; n = IRIS_RES_FAMILY_IRS_LEN; }
    else if (strcmp(key, "listas") == 0) { data = IRIS_RES_LISTS_IRS; n = IRIS_RES_LISTS_IRS_LEN; }
    else if (strcmp(key, "efeitos") == 0) { data = IRIS_RES_WRITE_IRS; n = IRIS_RES_WRITE_IRS_LEN; }
    else if (strcmp(key, "rainhas") == 0) { data = IRIS_RES_QUEENS_IRS; n = IRIS_RES_QUEENS_IRS_LEN; }
    else if (strcmp(key, "programa") == 0) { data = IRIS_RES_PROGRAMA_IRS; n = IRIS_RES_PROGRAMA_IRS_LEN; }
    else return false;
    *text = (const char *)data; *len = n;
    return true;
}

/* ------------------------------------------------------------------ */
/* Resumo para a API                                                   */
/* ------------------------------------------------------------------ */

char *ui_summary(void) {
    char *err = NULL;
    Ui *ui = ui_load_default(&err);
    if (!ui) { char *s = heap_printf("Erro Iris: %s\n", err ? err : "interface inválida"); free(err); return s; }
    int themes = ui->nthemes, examples = ui->nexamples, commands = ui->ncommands, docs = ui->ndocs, grammar = ui->ngrammar;
    int panels = 0, texts = 0, tabs = 0;
    for (int i = 0; i < ui->nnodes; i++) {
        const char *k = ui->nodes[i]->kind;
        if (strcmp(k, "painel") == 0) panels++;
        else if (strcmp(k, "titulo") == 0 || strcmp(k, "texto") == 0 || strcmp(k, "texto_dir") == 0) texts++;
        else if (strcmp(k, "aba") == 0) tabs++;
    }
    StrBuf views; sb_init(&views);
    for (int i = 0; i < ui->nviews; i++) {
        if (i) sb_append(&views, ", ");
        sb_appendf(&views, "%s=%s", ui->views[i].id, ui->views[i].label);
    }
    StrBuf out; sb_init(&out);
    sb_append(&out, "Iris — resumo da interface (TUI ANSI descrita em Tela, renderizada em C)\n");
    sb_append(&out, "front-end: Tela 1.0 (浏览器/界面/terminal.tela)\n");
    sb_appendf(&out, "ecrã: iris_tui %dx%d (--width/--height substituem)\n", ui->width, ui->height);
    sb_appendf(&out, "vistas: %s\n", views.data ? views.data : "");
    sb_appendf(&out, "janela: sonda (0,0) 100%%x100%%; %d nós visíveis, %d temas\n", ui->nnodes, themes);
    sb_append(&out, "cabeçalho: IRIS / SONDA / MOTOR LÓGICO; abas sessao.conhecimento e manual.iris\n");
    sb_append(&out, "painel esquerdo: base de conhecimento (UNIFICAÇÃO) com editor de código\n");
    sb_append(&out, "painel direito: leitura; CONJUNTOS DE CONHECIMENTO, soluções e GRAMÁTICA RÁPIDA\n");
    sb_append(&out, "consola: saída da sonda; entrada iris>\n");
    sb_append(&out, "manual: IRIS / MANUAL DA LINGUAGEM (camada manual)\n");
    sb_appendf(&out, "dados: %d exemplos, %d linhas de gramática, %d documentos, %d comandos\n",
               examples, grammar, docs, commands);
    sb_appendf(&out, "componentes: %d painéis, %d textos, %d abas\n", panels, texts, tabs);
    sb_append(&out, "renderização: caracteres de caixa e ANSI truecolor; sem HTML/JavaScript/CSS/Canvas/WebView\n");
    sb_free(&views);
    ui_free(ui); free(err);
    return sb_take(&out);
}

/* ------------------------------------------------------------------ */
/* Grelha de caracteres e cores ANSI                                   */
/* ------------------------------------------------------------------ */

typedef enum { COL_DEFAULT, COL_RGB } ColorKind;
typedef struct { ColorKind kind; Rgb rgb; } Color;
static Color color_default(void) { Color c = {COL_DEFAULT, {0, 0, 0}}; return c; }
static Color color_rgb(Rgb x) { Color c = {COL_RGB, x}; return c; }
static bool color_equal(Color a, Color b) {
    return a.kind == b.kind && (a.kind == COL_DEFAULT || (a.rgb.r == b.rgb.r && a.rgb.g == b.rgb.g && a.rgb.b == b.rgb.b));
}

typedef struct { uint32_t ch; Color fg; bool bold; } Cell;
typedef struct { int w, h; Cell *cells; } Frame;

static Frame *frame_new(int w, int h) {
    if (w < 1) w = 1; if (h < 1) h = 1;
    Frame *f = (Frame *)calloc(1, sizeof(Frame));
    if (!f) return NULL;
    f->w = w; f->h = h;
    f->cells = (Cell *)calloc((size_t)w * (size_t)h, sizeof(Cell));
    if (!f->cells) { free(f); return NULL; }
    for (int i = 0; i < w * h; i++) { f->cells[i].ch = ' '; f->cells[i].fg = color_default(); f->cells[i].bold = false; }
    return f;
}
static void frame_free(Frame *f) { if (f) { free(f->cells); free(f); } }
static void frame_set(Frame *f, int x, int y, uint32_t ch, Color fg, bool bold) {
    if (x < 0 || y < 0 || x >= f->w || y >= f->h) return;
    Cell *c = &f->cells[(size_t)y * (size_t)f->w + (size_t)x];
    c->ch = ch; c->fg = fg; c->bold = bold;
}
static int frame_text(Frame *f, int x, int y, int maxw, const char *text, Color fg, bool bold) {
    if (y < 0 || y >= f->h || x >= f->w || maxw <= 0) return 0;
    int limit = x + maxw; if (limit > f->w) limit = f->w;
    int cx = x; const char *p = text ? text : "";
    while (*p && cx < limit) {
        uint32_t cp; p += utf8_decode(p, &cp);
        if (cp == '\n' || cp == '\r' || cp == '\t') cp = ' ';
        frame_set(f, cx, y, cp, fg, bold); cx++;
    }
    return cx - x;
}
typedef struct { int x, y, w, h; } Geo;
static void frame_fill(Frame *f, Geo g, Color fg) {
    for (int y = g.y; y < g.y + g.h; y++) for (int x = g.x; x < g.x + g.w; x++) frame_set(f, x, y, ' ', fg, false);
}
static void frame_hline(Frame *f, int x, int y, int width, Color fg) {
    for (int i = 0; i < width; i++) frame_set(f, x + i, y, 0x2500, fg, false);
}
static int frame_row_end(Frame *f, int y) {
    int end = 0;
    for (int x = 0; x < f->w; x++) {
        Cell *c = &f->cells[(size_t)y * (size_t)f->w + (size_t)x];
        if (c->ch != ' ' || c->fg.kind != COL_DEFAULT || c->bold) end = x + 1;
    }
    return end;
}
static char *frame_to_plain(Frame *f) {
    StrBuf b; sb_init(&b);
    for (int y = 0; y < f->h; y++) {
        int end = frame_row_end(f, y);
        for (int x = 0; x < end; x++) {
            char enc[5]; size_t n = utf8_encode(f->cells[(size_t)y * (size_t)f->w + (size_t)x].ch, enc);
            sb_append_n(&b, enc, n);
        }
        sb_append_char(&b, '\n');
    }
    return sb_take(&b);
}
static void ansi_fg(StrBuf *b, Color c) {
    if (c.kind == COL_RGB) sb_appendf(b, "\x1b[38;2;%u;%u;%um", c.rgb.r, c.rgb.g, c.rgb.b);
    else sb_append(b, "\x1b[39m");
}
static char *frame_to_ansi(Frame *f) {
    StrBuf b; sb_init(&b);
    for (int y = 0; y < f->h; y++) {
        int end = frame_row_end(f, y);
        bool has_fg = false, last_bold = false; Color last_fg = color_default();
        for (int x = 0; x < end; x++) {
            Cell *c = &f->cells[(size_t)y * (size_t)f->w + (size_t)x];
            if (!has_fg || !color_equal(last_fg, c->fg)) { ansi_fg(&b, c->fg); last_fg = c->fg; has_fg = true; }
            if (last_bold != c->bold) sb_append(&b, c->bold ? "\x1b[1m" : "\x1b[22m");
            last_bold = c->bold;
            char enc[5]; size_t n = utf8_encode(c->ch, enc); sb_append_n(&b, enc, n);
        }
        sb_append(&b, "\x1b[0m");
        if (y + 1 < f->h) sb_append_char(&b, '\n');
    }
    return sb_take(&b);
}

/* ------------------------------------------------------------------ */
/* App TUI                                                             */
/* ------------------------------------------------------------------ */

typedef struct {
    Ui *ui;
    char *source;
    char *output;
    bool output_error;
    char *status;
    char *view;
    int example_index;
    char **solutions;
    int nsolutions;
    bool executed;
} App;

static char *plural_solucoes(int n) {
    return heap_printf("%d %s", n, n == 1 ? "solução" : "soluções");
}
static int binding_count(char **sol, int n) {
    int c = 0; for (int i = 0; i < n; i++) if (contains_binding(sol[i])) c++;
    return c;
}
static const char *app_example_title(const App *a) {
    if (a->example_index >= 0 && a->example_index < a->ui->nexamples) return a->ui->examples[a->example_index].title;
    return "livre";
}
static char *app_solution_label(const App *a) {
    int bindings = binding_count(a->solutions, a->nsolutions);
    if (bindings > 0) return heap_printf("%d", bindings);
    for (int i = 0; i < a->nsolutions; i++) if (strcmp(a->solutions[i], "isso.") == 0) return heap_strdup("ok");
    return heap_strdup("—");
}
static char *app_output_label(const App *a) {
    if (a->output_error) return heap_strdup("erro");
    if (!a->executed) return heap_strdup("pronta");
    if (!a->output || !*a->output) return heap_strdup("vazia");
    return heap_printf("saída · %d linhas", line_count(a->output));
}
static void app_clear_results(App *a) {
    free(a->output); a->output = heap_strdup("");
    a->output_error = false; a->executed = false;
    free_solutions(&a->solutions, &a->nsolutions);
}
static bool app_load_example(App *a, int number) {
    int idx = -1;
    for (int i = 0; i < a->ui->nexamples; i++) if (a->ui->examples[i].num == number) { idx = i; break; }
    if (idx < 0) return false;
    const char *src = ""; size_t len = 0;
    if (!ui_source_for_example(a->ui->examples[idx].key, &src, &len)) src = "";
    char *copy = (char *)malloc(len + 1);
    memcpy(copy, src, len); copy[len] = '\0';
    free(a->source); a->source = copy;
    a->example_index = idx;
    app_clear_results(a);
    replace_str(&a->view, a->ui->default_view);
    return true;
}
static App *app_new(Ui *ui) {
    App *a = (App *)calloc(1, sizeof(App));
    a->ui = ui;
    a->source = heap_strdup(""); a->output = heap_strdup("");
    a->status = heap_strdup("pronto"); a->view = heap_strdup(ui->default_view);
    a->example_index = -1;
    if (ui->nexamples > 0) app_load_example(a, 1);
    replace_str(&a->status, "pronto");
    return a;
}
static void app_free(App *a) {
    if (!a) return;
    free(a->source); free(a->output); free(a->status); free(a->view);
    free_solutions(&a->solutions, &a->nsolutions);
    free(a);
}
static void app_set_execution(App *a, int is_error) {
    char *raw = NULL;
    int code = iris_execute(a->source, &raw);
    bool err = code != 0; (void)is_error;
    char *trimmed = trim_trailing_newlines(raw ? raw : "");
    free(raw);
    free(a->output); a->output = trimmed;
    a->output_error = err;
    derive_solutions(trimmed, err, &a->solutions, &a->nsolutions);
    a->executed = true;
    replace_str(&a->view, a->ui->default_view);
    int b = binding_count(a->solutions, a->nsolutions);
    if (err) replace_str(&a->status, "erro de execução");
    else if (b > 0) { char *p = plural_solucoes(b); char *full = heap_printf("ok · %s", p); replace_str(&a->status, full); free(p); free(full); }
    else if (a->nsolutions > 0) replace_str(&a->status, "ok");
    else replace_str(&a->status, "executado");
}
static void app_clear(App *a) {
    app_clear_results(a); replace_str(&a->status, "limpo");
}
static bool app_toggle_help(App *a) {
    if (a->ui->nviews < 2) { replace_str(&a->status, "sem manual"); return false; }
    const char *manual = a->ui->views[1].id;
    for (int i = 0; i < a->ui->nviews; i++) if (strcmp(a->ui->views[i].id, "manual") == 0) { manual = a->ui->views[i].id; break; }
    if (strcmp(a->view, manual) == 0) { replace_str(&a->view, a->ui->default_view); replace_str(&a->status, "sonda"); }
    else { replace_str(&a->view, manual); replace_str(&a->status, "manual"); }
    return true;
}

/* Resolve as chaves {estado}, {sessao}, ... de um texto Tela. */
static char *app_bind(App *a, const char *text, int width, int height) {
    StrBuf out; sb_init(&out);
    const char *rest = text;
    while (*rest) {
        const char *open = strchr(rest, '{');
        if (!open) { sb_append(&out, rest); rest = ""; break; }
        sb_append_n(&out, rest, (size_t)(open - rest));
        const char *close = strchr(open + 1, '}');
        if (!close) { sb_append(&out, open); rest = ""; break; }
        char *name = (char *)malloc((size_t)(close - open));
        if (name) { memcpy(name, open + 1, (size_t)(close - open - 1)); name[close - open - 1] = '\0'; }
        bool known = true;
        if (name && strcmp(name, "estado") == 0) sb_append(&out, a->status);
        else if (name && strcmp(name, "sessao") == 0) sb_append(&out, ui_view_label(a->ui, a->view));
        else if (name && strcmp(name, "cursor") == 0) sb_appendf(&out, "lin %d", line_count(a->source));
        else if (name && strcmp(name, "tamanho") == 0) sb_appendf(&out, "%dx%d", width, height);
        else if (name && strcmp(name, "exemplo") == 0) sb_append(&out, app_example_title(a));
        else if (name && strcmp(name, "sol_etiqueta") == 0) { char *x = app_solution_label(a); sb_append(&out, x); free(x); }
        else if (name && strcmp(name, "consola_etiqueta") == 0) { char *x = app_output_label(a); sb_append(&out, x); free(x); }
        else if (name && strcmp(name, "comandos") == 0) {
            for (int i = 0; i < a->ui->ncommands; i++) { if (i) sb_append(&out, " · "); sb_append(&out, a->ui->commands[i].first); }
        } else known = false;
        if (!known) { sb_append_char(&out, '{'); if (name) sb_append(&out, name); sb_append_char(&out, '}'); }
        free(name);
        rest = close + 1;
    }
    return sb_take(&out);
}

/* ------------------------------------------------------------------ */
/* Estado do browser gráfico (comandos vêm de browser.c)               */
/* ------------------------------------------------------------------ */

static void browser_fill_palette(Browser *b) {
    Ui *u = b->ui;
    b->palette.vazio = ui_theme(u, "vazio"); b->palette.casco = ui_theme(u, "casco");
    b->palette.painel = ui_theme(u, "painel"); b->palette.painel2 = ui_theme(u, "painel2");
    b->palette.linha = ui_theme(u, "linha"); b->palette.linha_quente = ui_theme(u, "linha_quente");
    b->palette.tinta = ui_theme(u, "tinta"); b->palette.esbatido = ui_theme(u, "esbatido");
    b->palette.apagado = ui_theme(u, "apagado"); b->palette.ciano = ui_theme(u, "ciano");
    b->palette.ciano_suave = ui_theme(u, "ciano_suave"); b->palette.magenta = ui_theme(u, "magenta");
    b->palette.ambar = ui_theme(u, "ambar"); b->palette.ok = ui_theme(u, "ok");
    b->palette.erro = ui_theme(u, "erro"); b->palette.branco = ui_theme(u, "branco");
    b->palette.codigo = ui_theme(u, "codigo"); b->palette.saida = ui_theme(u, "saida");
}

Browser *browser_new(void) {
    char *err = NULL;
    Ui *ui = ui_load_default(&err);
    if (!ui) { fprintf(stderr, "%s\n", err ? err : "Erro Tela"); free(err); return NULL; }
    Browser *b = (Browser *)calloc(1, sizeof(Browser));
    b->ui = ui; b->source = heap_strdup(""); b->output = heap_strdup("");
    b->status = heap_strdup("pronto"); b->selected = -1;
    browser_fill_palette(b);
    if (ui->nexamples > 0) browser_load_example(b, 1);
    replace_str(&b->status, "pronto");
    return b;
}
void browser_free(Browser *b) {
    if (!b) return;
    free(b->source); free(b->output); free(b->status);
    free_solutions(&b->solutions, &b->nsolutions);
    ui_free(b->ui); free(b);
}
bool browser_load_example(Browser *b, int number) {
    int idx = -1;
    for (int i = 0; i < b->ui->nexamples; i++) if (b->ui->examples[i].num == number) { idx = i; break; }
    if (idx < 0) return false;
    const char *src = ""; size_t len = 0;
    if (!ui_source_for_example(b->ui->examples[idx].key, &src, &len)) src = "";
    char *copy = (char *)malloc(len + 1); memcpy(copy, src, len); copy[len] = '\0';
    free(b->source); b->source = copy;
    b->selected = idx;
    free(b->output); b->output = heap_strdup("");
    b->error = false; b->executed = false;
    free_solutions(&b->solutions, &b->nsolutions);
    replace_str(&b->status, "exemplo ");
    { char *prefix = heap_printf("exemplo %d · %s", number, b->ui->examples[idx].hint); replace_str(&b->status, prefix); free(prefix); }
    return true;
}
void browser_set_source(Browser *b, const char *source, int lines) {
    replace_str(&b->source, source);
    free(b->output); b->output = heap_strdup("");
    b->error = false; b->executed = false; b->selected = -1;
    free_solutions(&b->solutions, &b->nsolutions);
    char *s = heap_printf("edição · %d linhas", lines); replace_str(&b->status, s); free(s);
}
void browser_run(Browser *b) {
    char *raw = NULL;
    int code = iris_execute(b->source, &raw);
    char *trimmed = trim_trailing_newlines(raw ? raw : "");
    free(raw);
    free(b->output); b->output = trimmed;
    b->error = code != 0; b->executed = true;
    derive_solutions(trimmed, b->error, &b->solutions, &b->nsolutions);
    int bindings = binding_count(b->solutions, b->nsolutions);
    if (b->error) replace_str(&b->status, "erro de execução");
    else if (bindings > 0) { char *p = plural_solucoes(bindings); char *s = heap_printf("ok · %s", p); replace_str(&b->status, s); free(s); free(p); }
    else if (b->nsolutions > 0) replace_str(&b->status, "ok");
    else replace_str(&b->status, "executado");
}
void browser_clear(Browser *b) {
    free(b->output); b->output = heap_strdup(""); b->error = false; b->executed = false;
    free_solutions(&b->solutions, &b->nsolutions);
    replace_str(&b->status, "limpo");
}
void browser_set_status(Browser *b, const char *fmt, ...) {
    va_list ap, cp; va_start(ap, fmt); va_copy(cp, ap);
    int n = vsnprintf(NULL, 0, fmt, cp); va_end(cp);
    if (n < 0) { va_end(ap); return; }
    char *p = (char *)malloc((size_t)n + 1);
    if (p) { vsnprintf(p, (size_t)n + 1, fmt, ap); replace_str(&b->status, p); free(p); }
    va_end(ap);
}
const char *browser_example_title(const Browser *b) {
    if (b->selected >= 0 && b->selected < b->ui->nexamples) return b->ui->examples[b->selected].title;
    return "livre";
}
const char *browser_address(const Browser *b) {
    static char buf[512];
    snprintf(buf, sizeof(buf), "iris://sonda/%s", ui_view_label(b->ui, b->ui->default_view));
    return buf;
}
char *browser_output_label(const Browser *b) {
    if (b->error) return heap_strdup("erro");
    if (!b->executed) return heap_strdup("pronta");
    if (!b->output || !*b->output) return heap_strdup("vazia");
    return heap_printf("saída · %d linhas", line_count(b->output));
}
char *browser_solution_label(const Browser *b) {
    int bindings = binding_count(b->solutions, b->nsolutions);
    if (bindings > 0) return plural_solucoes(bindings);
    for (int i = 0; i < b->nsolutions; i++) if (strcmp(b->solutions[i], "isso.") == 0) return heap_strdup("ok");
    return heap_strdup("—");
}
int browser_source_lines(const Browser *b) { return line_count(b->source); }

/* ------------------------------------------------------------------ */
/* Renderer                                                            */
/* ------------------------------------------------------------------ */

static bool span_arg(const TArg *a, int total, int *out) {
    if (a->kind == TARG_INT) { if (a->i < 0) return false; *out = (int)a->i; return true; }
    if (a->kind == TARG_PCT) {
        double v = a->pct / 100.0 * (double)total;
        if (v < 0.0) return false;
        *out = (int)llround(v); return true;
    }
    return false;
}
static bool geo3(TNode *n, int w, int h, Geo *g) {
    if (n->nargs < 3) return false;
    int x, y, ww;
    if (!span_arg(&n->args[0], w, &x) || !span_arg(&n->args[1], h, &y) || !span_arg(&n->args[2], w, &ww)) return false;
    *g = (Geo){x, y, ww, 1}; return true;
}
static bool geo4(TNode *n, int w, int h, Geo *g) {
    if (n->nargs < 4) return false;
    int x, y, ww, hh;
    if (!span_arg(&n->args[0], w, &x) || !span_arg(&n->args[1], h, &y) ||
        !span_arg(&n->args[2], w, &ww) || !span_arg(&n->args[3], h, &hh)) return false;
    *g = (Geo){x, y, ww, hh}; return true;
}
static Color color_of_arg(Ui *ui, TNode *n, int idx, const char *fallback) {
    if ((int)n->nargs > idx) {
        TArg *a = &n->args[idx];
        if (a->kind == TARG_COLOR) return color_rgb(a->color);
        if (a->kind == TARG_ID) return color_rgb(ui_theme(ui, a->s));
    }
    return color_rgb(ui_theme(ui, fallback));
}
static bool style_bold(TNode *n, int idx) {
    if ((int)n->nargs <= idx) return false;
    TArg *a = &n->args[idx];
    return a->kind == TARG_ID && (strcmp(a->s, "titulo") == 0 || strcmp(a->s, "forte") == 0);
}

static char *utf8_upper_dup(const char *s) {
    StrBuf b; sb_init(&b);
    const char *p = s;
    while (*p) {
        uint32_t cp; p += utf8_decode(p, &cp);
        uint32_t up = (uint32_t)towupper((wint_t)cp);
        if (up == (uint32_t)WEOF) up = cp;
        char enc[5]; size_t n = utf8_encode(up, enc); sb_append_n(&b, enc, n);
    }
    return sb_take(&b);
}

typedef struct { const char *p; size_t n; } LineSpan;
static bool split_lines(const char *src, LineSpan **out, int *outn) {
    size_t len = strlen(src);
    int count = 0;
    for (size_t i = 0; i < len; i++) if (src[i] == '\n') count++;
    if (len > 0 && src[len - 1] != '\n') count++;
    LineSpan *v = count > 0 ? (LineSpan *)malloc(sizeof(LineSpan) * (size_t)count) : NULL;
    if (count > 0 && !v) { *out = NULL; *outn = 0; return false; }
    int k = 0; const char *p = src; const char *end = src + len;
    while (p < end) {
        const char *nl = memchr(p, '\n', (size_t)(end - p));
        const char *e = nl ? nl : end;
        v[k++] = (LineSpan){p, (size_t)(e - p)};
        if (!nl) break;
        p = nl + 1;
    }
    *out = v; *outn = count; return true;
}

typedef struct { char **v; int n, cap; } WrapLines;
static bool wrap_add(WrapLines *w, char *s) {
    if (w->n == w->cap) {
        int nc = w->cap ? w->cap * 2 : 8;
        char **nv = (char **)realloc(w->v, sizeof(char *) * (size_t)nc);
        if (!nv) return false;
        w->v = nv; w->cap = nc;
    }
    w->v[w->n++] = s; return true;
}
static void wrap_free(WrapLines *w) {
    for (int i = 0; i < w->n; i++) free(w->v[i]);
    free(w->v); w->v = NULL; w->n = w->cap = 0;
}
static bool is_utf8_space_at(const char *p) {
    uint32_t cp; utf8_decode(p, &cp); return utf8_is_space(cp);
}
/* Fiel ao algoritmo original: palavras, com divisão apenas quando a linha
   ainda está vazia; cada parágrafo é preservado. */
static WrapLines wrap_text(const char *text, int width) {
    if (width < 1) width = 1;
    WrapLines out; memset(&out, 0, sizeof(out));
    const char *para = text;
    for (;;) {
        const char *nl = strchr(para, '\n');
        size_t plen = nl ? (size_t)(nl - para) : strlen(para);
        if (plen == 0) {
            wrap_add(&out, heap_strdup(""));
        } else {
            StrBuf line; sb_init(&line); int line_len = 0;
            const char *p = para, *pend = para + plen;
            while (p < pend) {
                while (p < pend && is_utf8_space_at(p)) { uint32_t cp; p += utf8_decode(p, &cp); }
                if (p >= pend) break;
                const char *ws = p;
                while (p < pend && !is_utf8_space_at(p)) { uint32_t cp; p += utf8_decode(p, &cp); }
                const char *we = p;
                int word_len = 0; for (const char *q = ws; q < we;) { uint32_t cp; q += utf8_decode(q, &cp); word_len++; }
                if (line_len == 0) {
                    if (word_len <= width) {
                        sb_append_n(&line, ws, (size_t)(we - ws)); line_len = word_len;
                    } else {
                        int chunk = 0; const char *q = ws;
                        while (q < we) {
                            uint32_t cp; size_t n = utf8_decode(q, &cp); char enc[5]; size_t en = utf8_encode(cp, enc);
                            sb_append_n(&line, enc, en); q += n; chunk++; line_len++;
                            if (chunk == width) { wrap_add(&out, sb_take(&line)); sb_init(&line); chunk = 0; line_len = 0; }
                        }
                    }
                } else if (line_len + 1 + word_len <= width) {
                    sb_append_char(&line, ' '); sb_append_n(&line, ws, (size_t)(we - ws)); line_len += 1 + word_len;
                } else {
                    wrap_add(&out, sb_take(&line)); sb_init(&line);
                    sb_append_n(&line, ws, (size_t)(we - ws)); line_len = word_len;
                }
            }
            if (line_len > 0 || line.data) {
                if (line_len > 0) wrap_add(&out, sb_take(&line)); else sb_free(&line);
            }
        }
        if (!nl) break;
        para = nl + 1;
    }
    return out;
}

typedef struct {
    Frame *f;
    Ui *ui;
    App *app;
    int width, height;
    bool plain;
    bool has_cursor;
    int cursor_x, cursor_y;
} Renderer;

static void renderer_draw_text(Renderer *r, Geo g, const char *text, Color fg, bool bold, bool right) {
    if (g.h == 0) return;
    char *bound = app_bind(r->app, text, r->width, r->height);
    int length = (int)utf8_count(bound);
    int x = right ? g.x + (g.w > length ? g.w - length : 0) : g.x;
    frame_text(r->f, x, g.y, g.w, bound, fg, bold);
    free(bound);
}
static void renderer_draw_panel(Renderer *r, Geo g, const char *title, const char *tag) {
    if (g.w < 4 || g.h < 2) return;
    int x = g.x, y = g.y, w = g.w, h = g.h;
    int xe = x + w - 1, ye = y + h - 1;
    frame_fill(r->f, g, color_default());
    Color border = color_rgb(ui_theme(r->ui, "linha_quente"));
    frame_set(r->f, x, y, 0x250C, border, false);
    if (xe < r->width) frame_set(r->f, xe, y, 0x2510, border, false);
    if (ye < r->height) {
        frame_set(r->f, x, ye, 0x2514, border, false);
        if (xe < r->width) frame_set(r->f, xe, ye, 0x2518, border, false);
    }
    for (int off = 1; off < w - 1; off++) {
        int col = x + off; if (col >= r->width) break;
        frame_set(r->f, col, y, 0x2500, border, false);
        if (ye < r->height) frame_set(r->f, col, ye, 0x2500, border, false);
    }
    for (int off = 1; off < h - 1; off++) {
        int row = y + off; if (row >= r->height) break;
        frame_set(r->f, x, row, 0x2502, border, false);
        if (xe < r->width) frame_set(r->f, xe, row, 0x2502, border, false);
    }
    if (y >= r->height) return;
    char *tlabel = heap_printf(" %s ", title);
    int title_len = (int)utf8_count(tlabel);
    if (x + 1 < r->width) frame_text(r->f, x + 1, y, w - 2, tlabel, color_rgb(ui_theme(r->ui, "tinta")), true);
    if (tag && *tag) {
        char *taglabel = heap_printf(" %s ", tag);
        int tag_len = (int)utf8_count(taglabel);
        if (title_len + tag_len + 2 < w) {
            int tx = x + w - 1 - tag_len;
            frame_text(r->f, tx, y, tag_len, taglabel, color_rgb(ui_theme(r->ui, "ciano_suave")), false);
        }
        free(taglabel);
    }
    free(tlabel);
}

static void renderer_draw_editor(Renderer *r, Geo g) {
    if (g.w < 6 || g.h == 0) return;
    LineSpan *lines = NULL; int count = 0;
    split_lines(r->app->source, &lines, &count);
    int digits = 1; int t = count > 0 ? count : 1; while (t >= 10) { digits++; t /= 10; }
    int gutter = digits + 1;
    int code_x = g.x + gutter + 1;
    int code_w = g.w - (gutter + 1); if (code_w < 0) code_w = 0;
    int displayed = count > g.h ? g.h - 1 : count;
    for (int i = 0; i < displayed && i < count; i++) {
        int row = g.y + i;
        char num[32]; snprintf(num, sizeof(num), "%*d", digits, i + 1);
        Color nc = color_rgb(ui_theme(r->ui, i + 1 == count ? "ciano" : "apagado"));
        frame_text(r->f, g.x, row, digits, num, nc, false);
        frame_text(r->f, g.x + digits, row, 1, "│", color_rgb(ui_theme(r->ui, "linha")), false);
        char *line = (char *)malloc(lines[i].n + 1);
        memcpy(line, lines[i].p, lines[i].n); line[lines[i].n] = '\0';
        frame_text(r->f, code_x, row, code_w, line, color_rgb(ui_theme(r->ui, "codigo")), false);
        free(line);
    }
    if (count == 0) {
        frame_text(r->f, code_x, g.y, code_w, "(vazio — use editar)", color_rgb(ui_theme(r->ui, "apagado")), false);
    } else if (count > g.h) {
        char msg[64]; snprintf(msg, sizeof(msg), "… +%d linhas", count - displayed);
        frame_text(r->f, code_x, g.y + g.h - 1, code_w, msg, color_rgb(ui_theme(r->ui, "apagado")), false);
    }
    free(lines);
}

static void renderer_draw_output(Renderer *r, Geo g) {
    if (g.h == 0 || g.w == 0) return;
    size_t start = 0;
    size_t len = r->app->output ? strlen(r->app->output) : 0;
    size_t trimmed = r->app->output ? utf8_trim_len(r->app->output, len, &start) : 0;
    if (trimmed == 0) {
        frame_text(r->f, g.x, g.y, g.w, "(sem saída — executar para correr a base de conhecimento)",
                   color_rgb(ui_theme(r->ui, "apagado")), false);
        return;
    }
    WrapLines wl = wrap_text(r->app->output, g.w);
    int start_row = wl.n > g.h ? wl.n - g.h : 0;
    Color color = color_rgb(ui_theme(r->ui, r->app->output_error ? "erro" : "saida"));
    for (int i = start_row; i < wl.n && i - start_row < g.h; i++) {
        frame_text(r->f, g.x, g.y + (i - start_row), g.w, wl.v[i], color, false);
    }
    wrap_free(&wl);
}

static void renderer_draw_examples(Renderer *r, Geo g) {
    if (g.h == 0) return;
    if (r->ui->nexamples == 0) {
        frame_text(r->f, g.x, g.y, g.w, "(sem exemplos)", color_rgb(ui_theme(r->ui, "apagado")), false);
        return;
    }
    for (int i = 0; i < r->ui->nexamples && i < g.h; i++) {
        UiExample *e = &r->ui->examples[i];
        bool active = r->app->example_index == i;
        char *line = heap_printf("%s %d %s", active ? "›" : " ", e->num, e->title);
        Color c = color_rgb(ui_theme(r->ui, active ? "ambar" : "esbatido"));
        frame_text(r->f, g.x, g.y + i, g.w, line, c, active);
        free(line);
    }
}

static void renderer_draw_solutions(Renderer *r, Geo g) {
    if (g.h == 0) return;
    if (r->app->nsolutions == 0) {
        frame_text(r->f, g.x, g.y, g.w, "(sem soluções)", color_rgb(ui_theme(r->ui, "apagado")), false);
        return;
    }
    Color color = color_rgb(ui_theme(r->ui, r->app->output_error ? "erro" : "ok"));
    for (int i = 0; i < r->app->nsolutions && i < g.h; i++) {
        char *line = heap_printf("· %s", r->app->solutions[i]);
        frame_text(r->f, g.x, g.y + i, g.w, line, color, false);
        free(line);
    }
}

static void renderer_draw_grammar(Renderer *r, Geo g) {
    if (g.h == 0) return;
    for (int i = 0; i < r->ui->ngrammar && i < g.h; i++) {
        char *line = heap_printf("%s · %s", r->ui->grammar[i].first, r->ui->grammar[i].second);
        Color c = color_rgb(ui_theme(r->ui, i == 0 ? "ciano_suave" : "esbatido"));
        frame_text(r->f, g.x, g.y + i, g.w, line, c, false);
        free(line);
    }
}

static void renderer_draw_docs(Renderer *r, Geo g) {
    if (g.h == 0 || g.w == 0) return;
    int bottom = g.y + g.h;
    int row = g.y; bool first = true;
    for (int di = 0; di < r->ui->ndocs; di++) {
        UiDoc *item = &r->ui->docs[di];
        if (strcmp(item->kind, "secao") == 0) {
            if (!first) row++;
            if (row >= bottom) return;
            char *up = utf8_upper_dup(item->text);
            frame_text(r->f, g.x, row, g.w, up, color_rgb(ui_theme(r->ui, "ciano")), true);
            free(up); row++;
        } else if (strcmp(item->kind, "comandos") == 0) {
            for (int ci = 0; ci < r->ui->ncommands; ci++) {
                char *text = heap_printf("%s — %s", r->ui->commands[ci].first, r->ui->commands[ci].second);
                WrapLines wl = wrap_text(text, g.w);
                for (int wi = 0; wi < wl.n; wi++) {
                    if (row >= bottom) { wrap_free(&wl); free(text); return; }
                    frame_text(r->f, g.x, row, g.w, wl.v[wi], color_rgb(ui_theme(r->ui, "tinta")), false);
                    row++;
                }
                wrap_free(&wl); free(text);
            }
        } else {
            WrapLines wl = wrap_text(item->text, g.w);
            for (int wi = 0; wi < wl.n; wi++) {
                if (row >= bottom) { wrap_free(&wl); return; }
                frame_text(r->f, g.x, row, g.w, wl.v[wi], color_rgb(ui_theme(r->ui, "tinta")), false);
                row++;
            }
            wrap_free(&wl);
        }
        first = false;
    }
}

static void renderer_node(Renderer *r, TNode *n) {
    Geo g; const char *k = n->kind;
    if (strcmp(k, "janela") == 0) {
        if (geo4(n, r->width, r->height, &g)) frame_fill(r->f, g, color_default());
    } else if (strcmp(k, "titulo") == 0 || strcmp(k, "texto") == 0 || strcmp(k, "texto_dir") == 0) {
        if (geo3(n, r->width, r->height, &g)) {
            renderer_draw_text(r, g, arg_text_ui(n, 3), color_of_arg(r->ui, n, 5, "tinta"), style_bold(n, 4), strcmp(k, "texto_dir") == 0);
        }
    } else if (strcmp(k, "regua") == 0) {
        if (geo3(n, r->width, r->height, &g)) frame_hline(r->f, g.x, g.y, g.w, color_rgb(ui_theme(r->ui, "linha")));
    } else if (strcmp(k, "aba") == 0) {
        if (geo3(n, r->width, r->height, &g)) {
            const char *label = arg_text_ui(n, 3); const char *target = arg_id_ui(n, 4);
            bool active = strcmp(target, r->app->view) == 0;
            char *shown = active ? heap_printf("▸ %s", label) : heap_strdup(label);
            renderer_draw_text(r, g, shown, color_rgb(ui_theme(r->ui, active ? "ciano" : "apagado")), active, true);
            free(shown);
        }
    } else if (strcmp(k, "endereco") == 0) {
        if (geo3(n, r->width, r->height, &g)) {
            char *scheme = app_bind(r->app, arg_text_ui(n, 3), r->width, r->height);
            char *path = app_bind(r->app, arg_text_ui(n, 4), r->width, r->height);
            int used = frame_text(r->f, g.x, g.y, g.w, scheme, color_rgb(ui_theme(r->ui, "ciano_suave")), false);
            frame_text(r->f, g.x + used, g.y, g.w - used > 0 ? g.w - used : 0, path, color_rgb(ui_theme(r->ui, "tinta")), false);
            free(scheme); free(path);
        }
    } else if (strcmp(k, "estado") == 0) {
        if (geo3(n, r->width, r->height, &g)) renderer_draw_text(r, g, arg_text_ui(n, 3), color_rgb(ui_theme(r->ui, "esbatido")), false, true);
    } else if (strcmp(k, "painel") == 0) {
        if (geo4(n, r->width, r->height, &g)) {
            char *title = app_bind(r->app, arg_text_ui(n, 4), r->width, r->height);
            char *tag = app_bind(r->app, arg_text_ui(n, 5), r->width, r->height);
            renderer_draw_panel(r, g, title, tag);
            free(title); free(tag);
        }
    } else if (strcmp(k, "editor") == 0) {
        if (geo4(n, r->width, r->height, &g)) renderer_draw_editor(r, g);
    } else if (strcmp(k, "saida") == 0) {
        if (geo4(n, r->width, r->height, &g)) renderer_draw_output(r, g);
    } else if (strcmp(k, "exemplos") == 0) {
        if (geo4(n, r->width, r->height, &g)) renderer_draw_examples(r, g);
    } else if (strcmp(k, "cartoes") == 0) {
        if (geo4(n, r->width, r->height, &g)) renderer_draw_solutions(r, g);
    } else if (strcmp(k, "linhas") == 0) {
        if (geo4(n, r->width, r->height, &g)) renderer_draw_grammar(r, g);
    } else if (strcmp(k, "documentos") == 0) {
        if (geo4(n, r->width, r->height, &g)) renderer_draw_docs(r, g);
    } else if (strcmp(k, "entrada") == 0) {
        if (geo3(n, r->width, r->height, &g)) {
            char *prompt = app_bind(r->app, arg_text_ui(n, 3), r->width, r->height);
            int used = frame_text(r->f, g.x, g.y, g.w, prompt, color_rgb(ui_theme(r->ui, "ciano")), true);
            free(prompt);
            int cx = g.x + used; if (cx > r->width - 1) cx = r->width - 1;
            if (r->plain) frame_set(r->f, cx, g.y, '_', color_rgb(ui_theme(r->ui, "apagado")), false);
            else { r->has_cursor = true; r->cursor_x = cx; r->cursor_y = g.y; }
        }
    }
}

static void renderer_draw(Renderer *r) {
    for (int i = 0; i < r->ui->nnodes; i++) {
        TNode *n = r->ui->nodes[i];
        if (strcmp(n->view, r->ui->default_view) != 0 && strcmp(n->view, r->app->view) != 0) continue;
        renderer_node(r, n);
    }
}
static Frame *app_frame(App *a, int width, int height, bool plain, bool *has_cursor, int *cx, int *cy) {
    Frame *f = frame_new(width, height);
    Renderer r; memset(&r, 0, sizeof(r));
    r.f = f; r.ui = a->ui; r.app = a; r.width = width; r.height = height; r.plain = plain;
    renderer_draw(&r);
    if (has_cursor) *has_cursor = r.has_cursor;
    if (cx) *cx = r.cursor_x;
    if (cy) *cy = r.cursor_y;
    return f;
}

/* ------------------------------------------------------------------ */
/* Ciclo interactivo da TUI                                            */
/* ------------------------------------------------------------------ */

static void terminal_size(int *w, int *h) {
    *w = 80; *h = 24;
    struct winsize ws;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0 && ws.ws_row > 0) {
        *w = ws.ws_col; *h = ws.ws_row;
    }
}

static char *trim_copy(const char *s) {
    size_t start = 0; size_t n = utf8_trim_len(s, strlen(s), &start);
    char *p = (char *)malloc(n + 1);
    if (!p) return NULL;
    memcpy(p, s + start, n); p[n] = '\0';
    return p;
}

static bool edit_source(char **out_source, int *out_count, bool *out_eof) {
    puts("edição: escreva o código, uma linha de cada vez; termine com :fim.");
    StrBuf buf; sb_init(&buf); int count = 0; bool eof = false;
    char *line = NULL; size_t cap = 0;
    for (;;) {
        fputs("... ", stdout); fflush(stdout);
        ssize_t got = getline(&line, &cap, stdin);
        if (got < 0) { eof = true; break; }
        size_t len = (size_t)got;
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) len--;
        size_t st = 0;
        size_t tlen = utf8_trim_len(line, len, &st);
        if (tlen == 4 && memcmp(line + st, ":fim", 4) == 0) break;
        sb_append_n(&buf, line, len);
        sb_append_char(&buf, '\n');
        count++;
    }
    free(line);
    printf("edição concluída (%d linhas).\n", count);
    *out_source = sb_take(&buf); *out_count = count; *out_eof = eof;
    return true;
}

static void app_set_edit(App *a, const char *source, int count) {
    replace_str(&a->source, source);
    app_clear_results(a);
    replace_str(&a->view, a->ui->default_view);
    char *s = heap_printf("edição · %d linhas", count); replace_str(&a->status, s); free(s);
}

int tui_run(const char *tela_source) {
    char *err = NULL;
    Ui *ui = tela_source ? ui_load_tela(tela_source, &err) : ui_load_default(&err);
    if (!ui) { fprintf(stderr, "%s\n", err ? err : "Erro Tela"); free(err); return 2; }
    free(err);
    App *app = app_new(ui);
    int width, height; terminal_size(&width, &height);
    int status = 0;
    char *line = NULL; size_t cap = 0;
    for (;;) {
        bool has = false; int cx = 0, cy = 0;
        Frame *frame = app_frame(app, width, height, false, &has, &cx, &cy);
        char *ansi = frame_to_ansi(frame);
        fputs("\x1b[2J\x1b[H", stdout);
        fputs(ansi, stdout);
        if (has) fprintf(stdout, "\x1b[%d;%dH", cy + 1, cx + 1);
        fflush(stdout);
        free(ansi); frame_free(frame);
        ssize_t got = getline(&line, &cap, stdin);
        if (got < 0) { status = 0; break; }
        char *cmdline = trim_copy(line);
        if (!cmdline || !*cmdline) { free(cmdline); continue; }
        char *p = cmdline;
        while (*p && !utf8_is_space((uint32_t)(unsigned char)*p)) p++;
        char *verb = cmdline; bool had_space = *p != '\0';
        if (had_space) *p++ = '\0';
        while (*p == ' ' || *p == '\t') p++;
        char *rest = p;
        if (strcmp(verb, "executar") == 0) {
            app_set_execution(app, 0);
        } else if (strcmp(verb, "exemplo") == 0) {
            char *tok = rest; while (*tok && *tok != ' ' && *tok != '\t') tok++;
            char saved = *tok; *tok = '\0';
            if (!*rest) {
                char *s = heap_printf("exemplo N (1 a %d)", ui->nexamples); replace_str(&app->status, s); free(s);
            } else {
                bool numeric = true; for (const char *q = rest; *q; q++) if (*q < '0' || *q > '9') numeric = false;
                char *end = NULL; long v = numeric ? strtol(rest, &end, 10) : -1;
                if (!numeric || !end || *end || v < 0) replace_str(&app->status, "exemplo N: N é um inteiro");
                else if (!app_load_example(app, (int)v)) {
                    char *s = heap_printf("exemplo inválido (1 a %d)", ui->nexamples); replace_str(&app->status, s); free(s);
                } else {
                    int idx = app->example_index; const char *hint = idx >= 0 ? ui->examples[idx].hint : "";
                    char *s = heap_printf("exemplo %ld · %s", v, hint); replace_str(&app->status, s); free(s);
                }
            }
            (void)saved;
        } else if (strcmp(verb, "limpar") == 0) {
            app_clear(app);
        } else if (strcmp(verb, "ajuda") == 0) {
            app_toggle_help(app);
        } else if (strcmp(verb, "editar") == 0) {
            char *source = NULL; int count = 0; bool eof = false;
            edit_source(&source, &count, &eof);
            app_set_edit(app, source ? source : "", count);
            free(source);
            free(cmdline); cmdline = NULL;
            if (eof) break;
            continue;
        } else if (strcmp(verb, "sair") == 0) {
            free(cmdline); break;
        } else {
            int bytes = (int)utf8_prefix_bytes(verb, 24);
            char *s = heap_printf("comando desconhecido: %.*s", bytes, verb);
            replace_str(&app->status, s); free(s);
        }
        free(cmdline);
    }
    free(line);
    fputs("\x1b[0m\n", stdout);
    puts("até à vista.");
    fflush(stdout);
    app_free(app); ui_free(ui);
    return status;
}

int tui_dump(int width, int height, const char *tela_source) {
    char *err = NULL;
    Ui *ui = tela_source ? ui_load_tela(tela_source, &err) : ui_load_default(&err);
    if (!ui) { fprintf(stderr, "%s\n", err ? err : "Erro Tela"); free(err); return 2; }
    free(err);
    App *app = app_new(ui);
    int w = width > 0 ? width : ui->width;
    int h = height > 0 ? height : ui->height;
    if (w < 1) w = 1; if (h < 1) h = 1;
    Frame *frame = app_frame(app, w, h, true, NULL, NULL, NULL);
    char *plain = frame_to_plain(frame);
    fputs(plain, stdout);
    free(plain); frame_free(frame); app_free(app); ui_free(ui);
    return 0;
}
