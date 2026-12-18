/* Browser gráfico auto-desenhado: comandos, teclado e pintura no framebuffer. */
#include "iris.h"
#include "ui.h"
#include "gfx.h"

#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BROWSER_W 1020
#define BROWSER_H 700

typedef enum { BM_NORMAL, BM_EDIT, BM_HELP } BrowserMode;

typedef struct {
    Browser *b;
    char *input;
    char *edit;
    BrowserMode mode;
    bool quit;
} BrowserState;

typedef struct { double x, y, w, h; } BRect;

static char *bstrdup(const char *s) {
    size_t n = strlen(s) + 1; char *p = (char *)malloc(n); if (p) memcpy(p, s, n); return p;
}
static char *bprintf(const char *fmt, ...) {
    va_list ap, cp; va_start(ap, fmt); va_copy(cp, ap);
    int n = vsnprintf(NULL, 0, fmt, cp); va_end(cp);
    char *p = n >= 0 ? (char *)malloc((size_t)n + 1) : NULL;
    if (p) vsnprintf(p, (size_t)n + 1, fmt, ap);
    va_end(ap); return p;
}
static void bstr_append_cp(char **s, uint32_t cp) {
    char enc[5]; size_t en = utf8_encode(cp, enc);
    size_t old = strlen(*s);
    char *n = (char *)realloc(*s, old + en + 1);
    if (!n) return;
    memcpy(n + old, enc, en); n[old + en] = '\0'; *s = n;
}
static void bstr_append_text(char **s, const char *add) {
    size_t old = strlen(*s), n = strlen(add);
    char *p = (char *)realloc(*s, old + n + 1);
    if (!p) return;
    memcpy(p + old, add, n + 1); *s = p;
}
static void bstr_pop_cp(char **s) {
    size_t n = strlen(*s);
    if (n == 0) return;
    n--; while (n > 0 && ((unsigned char)(*s)[n] & 0xC0) == 0x80) n--;
    (*s)[n] = '\0';
}
static bool bstr_is_digits(const char *s) {
    if (!*s) return false;
    for (; *s; s++) if (*s < '0' || *s > '9') return false;
    return true;
}
static char *bstr_trim(const char *s) {
    size_t st = 0; size_t n = utf8_trim_len(s, strlen(s), &st);
    char *p = (char *)malloc(n + 1); if (!p) return NULL;
    memcpy(p, s + st, n); p[n] = '\0'; return p;
}
static int line_count_b(const char *s) {
    if (!s || !*s) return 0;
    int n = 0; size_t len = strlen(s);
    for (size_t i = 0; i < len; i++) if (s[i] == '\n') n++;
    if (s[len - 1] != '\n') n++;
    return n;
}

static char *unescape_keys(const char *script) {
    StrBuf b; sb_init(&b);
    const char *p = script;
    while (*p) {
        if (*p != '\\') { sb_append_char(&b, *p++); continue; }
        p++;
        if (!*p) break;
        switch (*p) {
            case 'n': sb_append_char(&b, '\n'); p++; break;
            case 'b': sb_append_char(&b, '\b'); p++; break;
            case 't': sb_append_char(&b, '\t'); p++; break;
            case 'e': sb_append_char(&b, '\x1b'); p++; break;
            case 'u': {
                p++;
                bool braced = *p == '{'; if (braced) p++;
                uint32_t value = 0; int digits = 0;
                if (braced) {
                    while (*p && *p != '}') {
                        char c = *p++; int h = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
                        if (h >= 0) value = value * 16 + (uint32_t)h; digits++;
                    }
                    if (*p == '}') p++;
                } else {
                    for (int i = 0; i < 4 && *p; i++) {
                        char c = *p; int h = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
                        if (h < 0) break;
                        value = value * 16 + (uint32_t)h; digits++; p++;
                    }
                }
                if (digits > 0 && value <= 0x10FFFF && !(value >= 0xD800 && value <= 0xDFFF)) {
                    char enc[5]; size_t en = utf8_encode(value, enc); sb_append_n(&b, enc, en);
                }
                break;
            }
            default: sb_append_char(&b, *p++); break;
        }
    }
    return sb_take(&b);
}

static void handle_key(GKey key, BrowserState *st) {
    if (st->mode == BM_HELP) {
        if (key.kind == GKEY_ESCAPE || key.kind == GKEY_ENTER || key.kind == GKEY_QUIT) st->mode = BM_NORMAL;
        return;
    }
    if (st->mode == BM_EDIT) {
        switch (key.kind) {
            case GKEY_ESCAPE: browser_set_source(st->b, st->edit, line_count_b(st->edit)); st->mode = BM_NORMAL; break;
            case GKEY_ENTER: bstr_append_text(&st->edit, "\n"); break;
            case GKEY_BACKSPACE: bstr_pop_cp(&st->edit); break;
            case GKEY_TAB: bstr_append_text(&st->edit, "  "); break;
            case GKEY_CHAR: bstr_append_cp(&st->edit, key.ch); break;
            case GKEY_QUIT: st->quit = true; break;
        }
        return;
    }
    switch (key.kind) {
        case GKEY_QUIT: st->quit = true; break;
        case GKEY_ESCAPE: st->input[0] = '\0'; break;
        case GKEY_BACKSPACE: bstr_pop_cp(&st->input); break;
        case GKEY_TAB: bstr_append_text(&st->input, "  "); break;
        case GKEY_CHAR: bstr_append_cp(&st->input, key.ch); break;
        case GKEY_ENTER: {
            char *command = bstr_trim(st->input);
            st->input[0] = '\0';
            /* despacho dos verbos do browser */
            char *p = command; while (*p && *p != ' ' && *p != '\t') p++;
            char *rest = p;
            if (*p) { *p++ = '\0'; while (*p == ' ' || *p == '\t') p++; rest = p; } else rest = p;
            if (!*command) { /* vazio */ }
            else if (strcmp(command, "executar") == 0 || strcmp(command, "executa") == 0 || strcmp(command, "correr") == 0) browser_run(st->b);
            else if (strcmp(command, "exemplo") == 0 || strcmp(command, "carregar") == 0) {
                char *tok = rest; while (*tok && *tok != ' ' && *tok != '\t') tok++;
                if (!*rest) browser_set_status(st->b, "exemplo N (1 a %d)", st->b->ui->nexamples);
                else {
                    char save = *tok; *tok = '\0';
                    int value = -1; bool ok = bstr_is_digits(rest);
                    if (ok) { errno = 0; char *end = NULL; long v = strtol(rest, &end, 10); if (errno || !end || *end || v < 0) ok = false; else value = (int)v; }
                    *tok = save;
                    if (!ok) browser_set_status(st->b, "exemplo N: N é um inteiro");
                    else if (!browser_load_example(st->b, value)) browser_set_status(st->b, "exemplo inválido (1 a %d)", st->b->ui->nexamples);
                }
            }
            else if (strcmp(command, "limpar") == 0 || strcmp(command, "limpa") == 0) browser_clear(st->b);
            else if (strcmp(command, "ajuda") == 0 || strcmp(command, "manual") == 0 || strcmp(command, "?") == 0) st->mode = BM_HELP;
            else if (strcmp(command, "editar") == 0 || strcmp(command, "edita") == 0) {
                free(st->edit); st->edit = bstrdup(st->b->source); st->mode = BM_EDIT;
            }
            else if (strcmp(command, "sair") == 0 || strcmp(command, "sai") == 0) st->quit = true;
            else if (bstr_is_digits(command)) { browser_load_example(st->b, (int)strtol(command, NULL, 10)); }
            else browser_set_status(st->b, "comando desconhecido: %s · ajuda", command);
            free(command);
            break;
        }
    }
}

static void feed_keys(const char *script, BrowserState *st) {
    char *decoded = unescape_keys(script);
    const char *p = decoded;
    while (*p && !st->quit) {
        uint32_t cp; p += utf8_decode(p, &cp);
        GKey key; memset(&key, 0, sizeof(key));
        if (cp == '\n') key.kind = GKEY_ENTER;
        else if (cp == '\b') key.kind = GKEY_BACKSPACE;
        else if (cp == '\x1b') key.kind = GKEY_ESCAPE;
        else if (cp == '\t') key.kind = GKEY_TAB;
        else { key.kind = GKEY_CHAR; key.ch = cp; }
        handle_key(key, st);
    }
    free(decoded);
}

/* ------------------------------------------------------------------ */
/* Pintura partilhada entre a janela e `render --out`                  */
/* ------------------------------------------------------------------ */

typedef struct { const char *p; size_t n; } GfxLine;
static int gfx_split_lines(const char *src, GfxLine **out) {
    size_t len = strlen(src); int count = 0;
    for (size_t i = 0; i < len; i++) if (src[i] == '\n') count++;
    if (len > 0 && src[len - 1] != '\n') count++;
    GfxLine *v = count > 0 ? (GfxLine *)malloc(sizeof(GfxLine) * (size_t)count) : NULL;
    int k = 0; const char *p = src, *end = src + len;
    while (p < end && k < count) {
        const char *nl = memchr(p, '\n', (size_t)(end - p));
        const char *e = nl ? nl : end;
        v[k++] = (GfxLine){p, (size_t)(e - p)};
        if (!nl) break;
        p = nl + 1;
    }
    *out = v; return count;
}
static char *gfx_slice_trim(const char *p, size_t n) {
    size_t st = 0; size_t tlen = utf8_trim_len(p, n, &st);
    char *s = (char *)malloc(tlen + 1); memcpy(s, p + st, tlen); s[tlen] = '\0'; return s;
}
typedef struct { char **v; int n, cap; } GfxLines;
static void gfx_lines_add(GfxLines *w, char *s) {
    if (w->n == w->cap) { int nc = w->cap ? w->cap * 2 : 8; w->v = (char **)realloc(w->v, sizeof(char *) * (size_t)nc); w->cap = nc; }
    w->v[w->n++] = s;
}
static void gfx_lines_free(GfxLines *w) { for (int i = 0; i < w->n; i++) free(w->v[i]); free(w->v); memset(w, 0, sizeof(*w)); }
/* Quebra medindo a largura real dos glifos, como o browser original. */
static GfxLines gfx_wrap(Canvas *c, const char *text, double size, double width) {
    GfxLines out; memset(&out, 0, sizeof(out));
    StrBuf line; sb_init(&line);
    const char *p = text;
    while (*p) {
        uint32_t cp; size_t n = utf8_decode(p, &cp); char enc[5]; size_t en = utf8_encode(cp, enc);
        if (cp == '\n') {
            gfx_lines_add(&out, sb_take(&line)); sb_init(&line); p += n; continue;
        }
        sb_reserve(&line, en); memcpy(line.data + line.len, enc, en); line.len += en; line.data[line.len] = '\0';
        if (canvas_text_width(c, size, line.data ? line.data : "") > width && line.len > en) {
            line.len -= en; line.data[line.len] = '\0';
            if (line.len == 0) { sb_append_n(&line, enc, en); }
            gfx_lines_add(&out, sb_take(&line)); sb_init(&line);
            sb_append_n(&line, enc, en);
        }
        p += n;
    }
    if (line.len > 0) gfx_lines_add(&out, sb_take(&line)); else sb_free(&line);
    if (out.n == 0) gfx_lines_add(&out, bstrdup(""));
    return out;
}

static void gfx_panel(Canvas *c, BRect r, const char *title, Rgb fill, Rgb line, Rgb accent,
                      const char *tag, Rgb tag_color) {
    canvas_rounded(c, r.x, r.y, r.w, r.h, 10.0, &fill, &line);
    canvas_text_bold(c, r.x + 14.0, r.y + 11.0, 11.5, accent, title);
    canvas_line(c, r.x + 12.0, r.y + 31.0, r.x + r.w - 12.0, r.y + 31.0, line);
    if (tag && *tag) {
        double tw = canvas_text_width(c, 9.5, tag);
        if (r.x + 14.0 + canvas_text_width(c, 11.5, title) + tw + 40.0 < r.x + r.w) {
            canvas_text(c, r.x + r.w - tw - 12.0, r.y + 12.0, 9.5, tag_color, tag);
        }
    }
}
static void gfx_draw_source(Canvas *c, BRect r, Browser *b) {
    Palette *p = &b->palette;
    GfxLine *lines = NULL; int nl = gfx_split_lines(b->source, &lines);
    int digits = 1, temp = nl > 0 ? nl : 1; while (temp >= 10) { digits++; temp /= 10; }
    double gutter = 18.0 + digits * 7.0;
    double code_x = r.x + gutter + 10.0, code_w = r.x + r.w - code_x - 14.0;
    double row_h = 16.0; int max_rows = (int)((r.h - 42.0) / row_h); if (max_rows < 1) max_rows = 1;
    if (nl > max_rows) { max_rows--; if (max_rows < 1) max_rows = 1; }
    int shown = nl < max_rows ? nl : max_rows;
    double y = r.y + 40.0;
    for (int i = 0; i < shown; i++) {
        char num[32]; snprintf(num, sizeof(num), "%*d", digits, i + 1);
        canvas_text(c, r.x + 14.0, y, 10.0, i + 1 == nl ? p->ambar : p->apagado, num);
        canvas_text(c, r.x + gutter - 4.0, y, 10.0, p->linha, "│");
        char *trimmed = gfx_slice_trim(lines[i].p, lines[i].n);
        if (!*trimmed) { free(trimmed); y += row_h; continue; }
        if (trimmed[0] == '%') {
            canvas_text_fit(c, code_x, y, 11.0, p->esbatido, trimmed, code_w); free(trimmed); y += row_h; continue;
        }
        size_t he = 0; while (trimmed[he] && trimmed[he] != '(') { uint32_t cp; size_t n = utf8_decode(trimmed + he, &cp); if (utf8_is_space(cp)) break; he += n; }
        char *head = (char *)malloc(he + 1); memcpy(head, trimmed, he); head[he] = '\0';
        Rgb fg = p->codigo;
        if (strcmp(head, "facto") == 0 || strcmp(head, "regra") == 0) fg = p->magenta;
        else if (strcmp(head, "consultar") == 0) fg = p->ciano_suave;
        else if (strcmp(head, "funcao") == 0 || strcmp(head, "início") == 0 || strcmp(head, "enquanto") == 0 || strcmp(head, "se") == 0 || strcmp(head, "retornar") == 0) fg = p->ambar;
        double used = canvas_text_width(c, 11.0, head);
        canvas_text(c, code_x, y, 11.0, fg, head);
        if (trimmed[he] && used < code_w) canvas_text_fit(c, code_x + used, y, 11.0, p->tinta, trimmed + he, code_w - used);
        free(head); free(trimmed); y += row_h;
    }
    if (nl == 0) canvas_text_fit(c, code_x, r.y + 40.0, 11.0, p->apagado, "(vazio — use editar)", code_w);
    else if (nl > shown) {
        char *note = bprintf("… +%d linhas · use editar", nl - shown);
        canvas_text_fit(c, code_x, r.y + r.h - 20.0, 9.5, p->apagado, note, code_w); free(note);
    }
    free(lines);
}
static void gfx_draw_output(Canvas *c, BRect r, Browser *b) {
    Palette *p = &b->palette;
    double split = round(r.w * 0.60), text_x = r.x + 14.0, text_w = split - 26.0;
    canvas_line(c, r.x + split, r.y + 38.0, r.x + split, r.y + r.h - 12.0, p->linha);
    int row_h = 15; int max_rows = (int)((r.h - 48.0) / row_h); if (max_rows < 1) max_rows = 1;
    double y = r.y + 40.0;
    if (!b->output || utf8_trim_len(b->output, strlen(b->output), NULL) == 0) {
        canvas_text_fit(c, text_x, y, 10.5, p->apagado, "(sem saída — executar para correr a base)", text_w);
    } else {
        GfxLines all; memset(&all, 0, sizeof(all));
        const char *q = b->output;
        for (;;) {
            const char *nl = strchr(q, '\n'); size_t len = nl ? (size_t)(nl - q) : strlen(q);
            if (len == 0) { gfx_lines_add(&all, bstrdup("")); }
            else {
                char *raw = (char *)malloc(len + 1); memcpy(raw, q, len); raw[len] = '\0';
                GfxLines wl = gfx_wrap(c, raw, 10.5, text_w); free(raw);
                for (int i = 0; i < wl.n; i++) gfx_lines_add(&all, wl.v[i]);
                wl.v = NULL; wl.n = wl.cap = 0; free(wl.v);
            }
            if (!nl) break; q = nl + 1;
        }
        int start = all.n > max_rows ? all.n - max_rows : 0;
        Rgb color = b->error ? p->erro : p->saida;
        for (int i = start; i < all.n; i++) { canvas_text_fit(c, text_x, y, 10.5, color, all.v[i], text_w); y += row_h; }
        gfx_lines_free(&all);
    }
    double sol_x = r.x + split + 14.0, sol_w = r.w - split - 26.0;
    canvas_text(c, sol_x, r.y + 40.0, 9.5, p->esbatido, "soluções");
    double sy = r.y + 56.0; int sol_rows = (int)((r.h - 66.0) / 14.0); if (sol_rows < 1) sol_rows = 1;
    if (b->nsolutions == 0) canvas_text_fit(c, sol_x, sy, 10.0, p->apagado, "—", sol_w);
    else for (int i = 0; i < b->nsolutions && i < sol_rows; i++) {
        char *line = bprintf("· %s", b->solutions[i]);
        canvas_text_fit(c, sol_x, sy, 10.0, p->ok, line, sol_w); free(line); sy += 14.0;
    }
}
static void gfx_draw_examples(Canvas *c, BRect r, Browser *b) {
    Palette *p = &b->palette; Ui *u = b->ui;
    if (u->nexamples == 0) { canvas_text(c, r.x + 14.0, r.y + 42.0, 10.0, p->apagado, "(sem exemplos)"); return; }
    double pitch = (r.h - 44.0) / (double)u->nexamples; if (pitch > 40.0) pitch = 40.0; if (pitch < 24.0) pitch = 24.0;
    bool with_hint = pitch >= 33.0; double y = r.y + 40.0;
    for (int i = 0; i < u->nexamples; i++) {
        if (y + pitch > r.y + r.h - 2.0) break;
        bool active = b->selected == i;
        if (active) { canvas_rounded(c, r.x + 8.0, y - 4.0, r.w - 16.0, pitch - 3.0, 7.0, &p->painel2, &p->linha); canvas_fill(c, r.x + 8.0, y - 4.0, 3.0, pitch - 3.0, p->ambar); }
        canvas_text(c, r.x + 16.0, y, 10.0, active ? p->ambar : p->apagado, active ? "›" : " ");
        char num[32]; snprintf(num, sizeof(num), "%d", u->examples[i].num);
        canvas_text(c, r.x + 30.0, y, 10.0, p->esbatido, num);
        canvas_text_fit(c, r.x + 46.0, y, 11.0, active ? p->ambar : p->tinta, u->examples[i].title, r.w - 62.0);
        if (with_hint) canvas_text_fit(c, r.x + 30.0, y + 14.0, 9.0, p->esbatido, u->examples[i].hint, r.w - 46.0);
        y += pitch;
    }
}
static void gfx_draw_solutions(Canvas *c, BRect r, Browser *b) {
    Palette *p = &b->palette; int rows = (int)((r.h - 44.0) / 14.0); if (rows < 1) rows = 1;
    Rgb color = b->error ? p->erro : p->ok;
    if (b->nsolutions == 0) { canvas_text_fit(c, r.x + 14.0, r.y + 40.0, 10.0, p->apagado, "(sem soluções — executar)", r.w - 28.0); return; }
    double y = r.y + 39.0;
    for (int i = 0; i < b->nsolutions && i < rows; i++) { char *line = bprintf("· %s", b->solutions[i]); canvas_text_fit(c, r.x + 14.0, y, 10.0, color, line, r.w - 28.0); free(line); y += 14.0; }
}
static void gfx_draw_grammar(Canvas *c, BRect r, Browser *b) {
    Palette *p = &b->palette; double y = r.y + 40.0, bottom = r.y + r.h - 8.0;
    for (int i = 0; i < b->ui->ngrammar; i++) {
        if (y + 16.0 > bottom) return;
        const char *code = b->ui->grammar[i].first, *label = b->ui->grammar[i].second;
        canvas_text(c, r.x + 14.0, y, 9.5, p->ciano, code);
        double label_x = r.x + r.w - canvas_text_width(c, 9.0, label) - 12.0;
        if (label_x > r.x + 16.0 + canvas_text_width(c, 9.5, code) + 8.0) canvas_text(c, label_x, y, 9.0, p->esbatido, label);
        y += 16.0;
    }
    if (y + 18.0 > bottom) return; y += 4.0;
    canvas_text(c, r.x + 14.0, y, 9.0, p->apagado, "COMANDOS"); y += 15.0;
    double x = r.x + 14.0, right = r.x + r.w - 12.0;
    for (int i = 0; i < b->ui->ncommands; i++) {
        const char *word = b->ui->commands[i].first;
        double chip = canvas_text_width(c, 9.0, word) + 14.0;
        if (x + chip > right) { x = r.x + 14.0; y += 18.0; if (y + 14.0 > bottom) return; }
        canvas_rounded(c, x, y - 3.0, chip, 16.0, 5.0, &p->painel2, &p->linha);
        canvas_text(c, x + 7.0, y, 9.0, p->ambar, word); x += chip + 4.0;
    }
}

static void gfx_draw_editor_modal(Canvas *c, const char *edit, Palette *p) {
    double width = (double)c->w, height = (double)c->h;
    Rgb veil = {4, 7, 10};
    canvas_fill(c, 0.0, 0.0, width, height, veil);
    BRect r = {56.0, 46.0, width - 112.0, height - 122.0};
    canvas_rounded(c, r.x, r.y, r.w, r.h, 12.0, &p->painel, &p->linha);
    canvas_text_bold(c, r.x + 20.0, r.y + 15.0, 13.0, p->ciano, "editar · Esc guarda e fecha");
    int lines_count = line_count_b(edit);
    char *count = bprintf("%d linhas · à espera", lines_count);
    double count_w = canvas_text_width(c, 9.5, count) + 2.0;
    canvas_text(c, r.x + r.w - count_w - 18.0, r.y + 17.0, 9.5, p->ambar, count); free(count);
    canvas_line(c, r.x + 16.0, r.y + 40.0, r.x + r.w - 16.0, r.y + 40.0, p->linha);
    GfxLine *lines = NULL; int nl = gfx_split_lines(edit, &lines);
    int digits = 1, temp = nl > 0 ? nl : 1; while (temp >= 10) { digits++; temp /= 10; }
    double y = r.y + 52.0, caret_x = r.x + 20.0, caret_y = y;
    for (int i = 0; i < nl; i++) {
        if (y > r.y + r.h - 34.0) break;
        char num[32]; snprintf(num, sizeof(num), "%*d", digits, i + 1);
        canvas_text(c, r.x + 20.0, y, 10.0, i + 1 == nl ? p->ambar : p->apagado, num);
        canvas_line(c, r.x + 20.0 + digits * 6.0 + 6.0, y - 2.0, r.x + 20.0 + digits * 6.0 + 6.0, y + 11.0, p->linha);
        double code_x = r.x + 32.0 + digits * 6.0;
        char *text = (char *)malloc(lines[i].n + 1); memcpy(text, lines[i].p, lines[i].n); text[lines[i].n] = '\0';
        canvas_text_fit(c, code_x, y, 11.0, p->tinta, text, r.x + r.w - code_x - 20.0);
        caret_x = code_x + canvas_text_width(c, 11.0, text); caret_y = y;
        free(text); y += 16.0;
    }
    canvas_fill(c, caret_x + 1.0, caret_y - 1.0, 1.5, 13.0, p->ambar);
    canvas_text_fit(c, r.x + 20.0, r.y + r.h - 26.0, 9.5, p->esbatido,
                    "Enter = nova linha · Backspace = apaga · Tab = dois espaços · Esc = guarda · Cmd-Q = sair", r.w - 40.0);
    free(lines);
}
static void gfx_draw_help(Canvas *c, Browser *b, Palette *p) {
    double width = (double)c->w, height = (double)c->h;
    Rgb veil = {4, 7, 10};
    canvas_fill(c, 0.0, 0.0, width, height, veil);
    double margin = width * 0.12; if (margin < 48.0) margin = 48.0;
    double mw = margin > 96.0 ? margin : 96.0;
    double hh = height - 118.0; if (hh > 366.0) hh = 366.0;
    BRect r = {margin, 44.0, width - mw, hh};
    canvas_rounded(c, r.x, r.y, r.w, r.h, 14.0, &p->painel, &p->linha);
    canvas_text_bold(c, r.x + 24.0, r.y + 16.0, 14.0, p->ciano, "ajuda · browser gráfico da Iris");
    const char *tag = "Esc / Enter fecha";
    double tag_w = canvas_text_width(c, 9.5, tag) + 2.0;
    canvas_text(c, r.x + r.w - tag_w - 20.0, r.y + 19.0, 9.5, p->esbatido, tag);
    canvas_line(c, r.x + 20.0, r.y + 42.0, r.x + r.w - 20.0, r.y + 42.0, p->linha);
    canvas_text(c, r.x + 22.0, r.y + 54.0, 9.5, p->apagado, "COMANDOS DA LINHA IRIS>");
    double y = r.y + 72.0;
    for (int i = 0; i < b->ui->ncommands; i++) {
        if (y > r.y + r.h - 150.0) break;
        const char *word = b->ui->commands[i].first, *description = b->ui->commands[i].second;
        canvas_rounded(c, r.x + 22.0, y - 3.0, 96.0, 19.0, 5.0, &p->painel2, NULL);
        canvas_text(c, r.x + 31.0, y, 10.5, p->ciano, word);
        canvas_text_fit(c, r.x + 130.0, y, 10.0, p->tinta, description, r.w - 156.0);
        y += 23.0;
    }
    double base = r.y + r.h - 118.0;
    canvas_line(c, r.x + 20.0, base - 10.0, r.x + r.w - 20.0, base - 10.0, p->linha);
    double column = (r.w - 56.0) / 2.0, left_x = r.x + 22.0, right_x = r.x + 34.0 + column;
    canvas_text(c, left_x, base, 9.5, p->apagado, "GRAMÁTICA");
    double gy = base + 17.0;
    for (int i = 0; i < b->ui->ngrammar && gy <= r.y + r.h - 44.0; i++) {
        const char *code = b->ui->grammar[i].first, *label = b->ui->grammar[i].second;
        canvas_text_fit(c, left_x, gy, 9.5, p->ciano, code, column - 66.0);
        double lw = canvas_text_width(c, 9.0, label) + 2.0;
        canvas_text(c, left_x + column - lw - 8.0, gy, 9.0, p->esbatido, label);
        gy += 16.0;
    }
    canvas_text(c, right_x, base, 9.5, p->apagado, "PAINÉIS");
    double py = base + 17.0;
    const char *notes[] = {
        "base de conhecimento · facto, regra, consultar", "saída da sonda · texto e soluções",
        "conjuntos · exemplo N troca a base", "gramática rápida · verbos e ciclo principal"
    };
    for (int i = 0; i < 4 && py <= r.y + r.h - 44.0; i++) {
        canvas_text_fit(c, right_x, py, 9.5, p->tinta, notes[i], column - 8.0); py += 16.0;
    }
    canvas_line(c, r.x + 20.0, r.y + r.h - 38.0, r.x + r.w - 20.0, r.y + r.h - 38.0, p->linha);
    canvas_text_fit(c, r.x + 22.0, r.y + r.h - 28.0, 9.5, p->esbatido,
                    "Enter executa · Tab dois espaços · Esc limpa a linha · Cmd-Q fecha · manual completo: iris ui",
                    r.w - 44.0);
}

static double clampd(double v, double lo, double hi) { return v < lo ? lo : v > hi ? hi : v; }

static void browser_paint(Canvas *c, Browser *b, const char *input, BrowserMode mode, const char *edit) {
    Palette *p = &b->palette;
    double width = (double)c->w, height = (double)c->h, pad = 18.0, body_y = 118.0;
    double status_h = 26.0, input_y = height - status_h - 42.0;
    double body_h = input_y - 14.0 - body_y; if (body_h < 150.0) body_h = 150.0;
    canvas_fill(c, 0.0, 0.0, width, height, p->vazio);

    canvas_rounded(c, pad, 14.0, 36.0, 36.0, 18.0, &p->casco, &p->linha_quente);
    canvas_text_bold(c, pad + 11.0, 22.0, 13.0, p->ciano, "IR");
    canvas_text_bold(c, 64.0, 14.0, 18.0, p->branco, "IRIS");
    canvas_text(c, 64.0, 38.0, 11.0, p->esbatido, "SONDA / MOTOR LÓGICO");
    double address_w = clampd(width * 0.38, 260.0, 390.0);
    double ax = width - address_w - pad;
    canvas_rounded(c, ax, 20.0, address_w, 26.0, 13.0, &p->casco, &p->linha);
    canvas_rounded(c, ax + 12.0, 30.0, 6.0, 6.0, 3.0, &p->ciano, NULL);
    canvas_text_fit(c, ax + 26.0, 26.0, 11.0, p->tinta, browser_address(b), address_w - 38.0);
    const char *tagline = "puro C · framebuffer RGBA";
    double tag_w = canvas_text_width(c, 10.0, tagline);
    if (ax - tag_w - 24.0 > 300.0) canvas_text_fit(c, ax - tag_w - 18.0, 26.0, 10.0, p->apagado, tagline, tag_w);

    const char *buttons[] = {"executar", "exemplo N", "limpar", "ajuda", "editar", "sair"};
    double bx = pad;
    for (int i = 0; i < 6; i++) {
        double bw = canvas_text_width(c, 11.5, buttons[i]) + 34.0; if (bw < 78.0) bw = 78.0;
        if (bx + bw > width - pad) break;
        Rgb bg = i == 0 ? p->painel2 : p->casco;
        Rgb border = i == 0 ? p->ciano : p->linha;
        Rgb fg = i == 0 ? p->ciano : p->esbatido;
        canvas_rounded(c, bx, 70.0, bw, 28.0, 8.0, &bg, &border);
        canvas_text(c, bx + 12.0, 77.0, 11.5, fg, buttons[i]);
        bx += bw + 8.0;
    }
    canvas_line(c, pad, 108.0, width - pad, 108.0, p->linha);

    double rail_w = clampd(width * 0.245, 196.0, 268.0), rail_x = width - rail_w - pad;
    double main_x = pad, main_w = rail_x - pad - 12.0; if (main_w < 280.0) main_w = 280.0;
    double editor_h = round(body_h * 0.58), output_h = body_h - editor_h - 12.0; if (output_h < 64.0) output_h = 64.0;
    double gap = 12.0;

    char *source_title = bprintf("base de conhecimento · %s", browser_example_title(b));
    char *source_tag = bprintf("%d linhas", browser_source_lines(b));
    BRect editor_rect = {main_x, body_y, main_w, editor_h};
    gfx_panel(c, editor_rect, source_title, p->painel, p->linha, p->ciano, source_tag, p->ciano_suave);
    gfx_draw_source(c, editor_rect, b);
    free(source_title); free(source_tag);

    char *out_lbl = browser_output_label(b), *sol_lbl = browser_solution_label(b);
    char *out_title = bprintf("saída da sonda · %s", out_lbl);
    char *out_tag = bprintf("soluções · %s", sol_lbl);
    BRect output_rect = {main_x, body_y + editor_h + gap, main_w, output_h};
    gfx_panel(c, output_rect, out_title, p->painel, p->linha, p->ciano, out_tag, p->ciano_suave);
    gfx_draw_output(c, output_rect, b);
    free(out_lbl); free(sol_lbl);
    free(out_title); free(out_tag);

    double examples_h = round(body_h * 0.40), solutions_h = round(body_h * 0.24);
    double grammar_h = body_h - examples_h - solutions_h - gap * 2.0; if (grammar_h < 60.0) grammar_h = 60.0;
    BRect examples_rect = {rail_x, body_y, rail_w, examples_h};
    char *examples_title = bprintf("CONJUNTOS DE CONHECIMENTO · %d", b->ui->nexamples);
    gfx_panel(c, examples_rect, examples_title, p->painel, p->linha, p->ciano, "exemplo N", p->ciano_suave);
    gfx_draw_examples(c, examples_rect, b); free(examples_title);

    BRect solutions_rect = {rail_x, body_y + examples_h + gap, rail_w, solutions_h};
    sol_lbl = browser_solution_label(b);
    gfx_panel(c, solutions_rect, "SOLUÇÕES", p->painel, p->linha, p->ciano, sol_lbl, p->ciano_suave);
    gfx_draw_solutions(c, solutions_rect, b); free(sol_lbl);

    BRect grammar_rect = {rail_x, body_y + examples_h + solutions_h + gap * 2.0, rail_w, grammar_h};
    gfx_panel(c, grammar_rect, "GRAMÁTICA RÁPIDA", p->painel, p->linha, p->ciano, "manual", p->ciano_suave);
    gfx_draw_grammar(c, grammar_rect, b);

    canvas_rounded(c, pad, input_y, width - pad * 2.0, 32.0, 9.0, &p->casco, &p->linha_quente);
    canvas_text_bold(c, pad + 12.0, input_y + 7.0, 12.5, p->ciano, "iris>");
    double prompt_w = canvas_text_width(c, 12.5, "iris>") + 10.0, text_x = pad + 12.0 + prompt_w;
    canvas_text_fit(c, text_x, input_y + 7.0, 12.5, p->tinta, input ? input : "", width - pad * 2.0 - prompt_w - 20.0);
    if (mode == BM_NORMAL) {
        double caret_x = text_x + canvas_text_width(c, 12.5, input ? input : "");
        canvas_fill(c, caret_x + 1.0, input_y + 8.0, 1.5, 15.0, p->ciano);
    }

    double bar_y = height - status_h;
    canvas_fill(c, 0.0, bar_y, width, status_h, p->painel2);
    canvas_line(c, 0.0, bar_y, width, bar_y, p->linha_quente);
    canvas_text(c, 16.0, bar_y + 6.0, 10.5, p->ciano, "IRIS");
    canvas_text(c, 56.0, bar_y + 6.0, 10.5, p->esbatido, "· sonda lógica e programa");
    const char *hint = "executar · exemplo N · limpar · ajuda · editar · sair";
    double hint_w = canvas_text_width(c, 10.0, hint) + 2.0, middle_x = 310.0, middle_limit;
    if (middle_x + 120.0 + hint_w + 20.0 < width) {
        canvas_text_fit(c, width - hint_w - 16.0, bar_y + 6.0, 10.0, p->apagado, hint, hint_w);
        middle_limit = width - hint_w - 26.0;
    } else {
        const char *sh = "Cmd-Q sair"; double sw = canvas_text_width(c, 10.0, sh) + 2.0;
        canvas_text_fit(c, width - sw - 16.0, bar_y + 6.0, 10.0, p->apagado, sh, sw);
        middle_limit = width - sw - 26.0;
    }
    char *estado = bprintf("%s · %d linhas · %s", b->status, browser_source_lines(b), browser_example_title(b));
    double avail = middle_limit - middle_x; if (avail < 60.0) avail = 60.0;
    canvas_text_fit(c, middle_x, bar_y + 6.0, 10.5, p->tinta, estado, avail); free(estado);

    if (mode == BM_EDIT) gfx_draw_editor_modal(c, edit ? edit : "", p);
    if (mode == BM_HELP) gfx_draw_help(c, b, p);
}

typedef struct {
    Browser *b;
    BrowserState st;
} WindowCtx;

static bool window_draw(Canvas *c, const GKey *key, void *ctx) {
    WindowCtx *wc = (WindowCtx *)ctx;
    if (key) handle_key(*key, &wc->st);
    browser_paint(c, wc->b, wc->st.input, wc->st.mode, wc->st.edit);
    return !wc->st.quit;
}

static int open_browser_window(Browser *b) {
    WindowCtx wc; memset(&wc, 0, sizeof(wc));
    wc.b = b; wc.st.b = b; wc.st.mode = BM_NORMAL;
    wc.st.input = bstrdup(""); wc.st.edit = bstrdup("");
    char *title = bprintf("Iris — browser gráfico · %s", browser_address(b));
    bool ok = gfx_run_window(title, BROWSER_W, BROWSER_H, window_draw, &wc);
    free(title); free(wc.st.input); free(wc.st.edit);
    return ok ? 0 : 1;
}

static bool parse_positive(const char *s, int *out) {
    if (!bstr_is_digits(s)) return false;
    errno = 0; char *end = NULL; long v = strtol(s, &end, 10);
    if (errno || !end || *end || v <= 0 || v > 100000) return false;
    *out = (int)v; return true;
}

int browser_command(int argc, char **argv) {
    const char *out_path = NULL; int width = BROWSER_W, height = BROWSER_H;
    int example = -1; const char *keys = NULL;
    for (int i = 0; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--out") == 0 || strcmp(a, "-o") == 0) {
            if (++i >= argc) { fputs("Iris: --out precisa de um caminho\n", stderr); return 2; }
            out_path = argv[i];
        } else if (strcmp(a, "--width") == 0) {
            if (++i >= argc || !parse_positive(argv[i], &width)) { fputs("Iris: --width precisa de um inteiro positivo\n", stderr); return 2; }
        } else if (strcmp(a, "--height") == 0) {
            if (++i >= argc || !parse_positive(argv[i], &height)) { fputs("Iris: --height precisa de um inteiro positivo\n", stderr); return 2; }
        } else if (strcmp(a, "--keys") == 0 || strcmp(a, "-k") == 0) {
            if (++i >= argc) { fputs("Iris: --keys precisa de um texto\n", stderr); return 2; }
            keys = argv[i];
        } else if (strcmp(a, "--example") == 0 || strcmp(a, "--exemplo") == 0 || strcmp(a, "-e") == 0) {
            if (++i >= argc || !bstr_is_digits(argv[i])) { fputs("Iris: --example precisa de um número\n", stderr); return 2; }
            errno = 0; long v = strtol(argv[i], NULL, 10);
            if (errno || v < 0 || v > 100000) { fputs("Iris: --example precisa de um número\n", stderr); return 2; }
            example = (int)v;
        } else if (strcmp(a, "--help") == 0 || strcmp(a, "-h") == 0) {
            puts("utilização: iris browser [--width N --height N]");
            puts("            iris render --out frame.ppm [--width N --height N] [--example N] [--keys TEXTO]");
            puts("  --out Caminho   escreve um fotograma auto-desenhado em PPM binário");
            puts("  --width N       largura da tela em píxeis (por omissão 1020)");
            puts("  --height N      altura da tela em píxeis (por omissão 700)");
            puts("  --example N     começa no conjunto N (1 a 5)");
            puts("  --keys TEXTO    repete um guião de teclas (\\n Enter, \\uXXXX carateres)");
            return 0;
        } else {
            fprintf(stderr, "Iris: opção de browser desconhecida '%s'\n", a);
            return 2;
        }
    }
    Browser *b = browser_new();
    if (!b) return 1;
    if (example >= 0) browser_load_example(b, example);
    if (!out_path) {
        int status = open_browser_window(b);
        browser_free(b);
        return status;
    }
    int cw = width > 640 ? width : 640, ch = height > 420 ? height : 420;
    Canvas *c = canvas_new(cw, ch);
    if (!c) { fputs("Iris: não é possível criar o framebuffer\n", stderr); browser_free(b); return 1; }
    BrowserMode mode = BM_NORMAL;
    BrowserState st; memset(&st, 0, sizeof(st));
    st.b = b; st.mode = mode; st.input = bstrdup(""); st.edit = bstrdup("");
    if (keys) {
        feed_keys(keys, &st);
        mode = st.mode;
    }
    browser_paint(c, b, st.input, mode, st.edit);
    errno = 0; bool ok = canvas_write_ppm(c, out_path);
    int saved = errno;
    if (ok) printf("escreveu %s (%dx%d)\n", out_path, cw, ch);
    else fprintf(stderr, "Iris: não é possível escrever %s: %s\n", out_path, strerror(saved));
    free(st.input); free(st.edit); canvas_free(c); browser_free(b);
    return ok ? 0 : 1;
}
