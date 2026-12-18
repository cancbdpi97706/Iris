/* Modelo da interface TUI/ gráfica partilhado entre ui.c e browser.c. */
#ifndef IRIS_UI_H
#define IRIS_UI_H

#include "iris.h"

typedef struct UiTheme { char *name; Rgb rgb; } UiTheme;
typedef struct UiView { char *id; char *label; } UiView;
typedef struct UiExample { char *key; int num; char *title; char *hint; } UiExample;
typedef struct UiDoc { char *kind; char *text; } UiDoc;
typedef struct UiPair { char *first; char *second; } UiPair;

typedef struct Ui {
    Arena *arena;
    int width, height;
    UiTheme *themes;
    int nthemes;
    UiView *views;
    int nviews;
    TNode **nodes;
    int nnodes;
    UiExample *examples;
    int nexamples;
    UiDoc *docs;
    int ndocs;
    UiPair *grammar;
    int ngrammar;
    UiPair *commands;
    int ncommands;
    char *default_view;
} Ui;

Ui *ui_load_default(char **errmsg);
Ui *ui_load_tela(const char *src, char **errmsg);
void ui_free(Ui *ui);
Rgb ui_theme(const Ui *ui, const char *name);
const char *ui_view_label(const Ui *ui, const char *id);
char *ui_summary(void);
int tui_run(const char *tela_source);
int tui_dump(int width, int height, const char *tela_source);

typedef struct Palette {
    Rgb vazio, casco, painel, painel2, linha, linha_quente, tinta, esbatido, apagado;
    Rgb ciano, ciano_suave, magenta, ambar, ok, erro, branco, codigo, saida;
} Palette;

typedef struct Browser {
    Ui *ui;
    Palette palette;
    char *source;
    char *output;
    bool error;
    char *status;
    int selected;
    char **solutions;
    int nsolutions;
    bool executed;
} Browser;

Browser *browser_new(void);
void browser_free(Browser *b);
bool browser_load_example(Browser *b, int number);
void browser_set_source(Browser *b, const char *source, int lines);
void browser_run(Browser *b);
void browser_clear(Browser *b);
void browser_set_status(Browser *b, const char *fmt, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 2, 3)))
#endif
    ;
const char *browser_example_title(const Browser *b);
const char *browser_address(const Browser *b);
char *browser_output_label(const Browser *b);
char *browser_solution_label(const Browser *b);
int browser_source_lines(const Browser *b);
int browser_command(int argc, char **argv);

/* Utilitários de texto partilhados. */
bool ui_source_for_example(const char *key, const char **text, size_t *len);
void ui_solutions_update(Browser *b);

#endif
