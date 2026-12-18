/* Canvas RGBA, escrita PPM e janela nativa auto-desenhada (Cocoa via C). */
#ifndef IRIS_GFX_H
#define IRIS_GFX_H

#include "iris.h"

typedef struct Canvas {
    int w, h;
    unsigned char *buf;
    void *ctx;
    void *space;
} Canvas;

typedef enum { GKEY_CHAR, GKEY_ENTER, GKEY_BACKSPACE, GKEY_ESCAPE, GKEY_QUIT, GKEY_TAB } GKeyKind;
typedef struct { GKeyKind kind; uint32_t ch; } GKey;

Canvas *canvas_new(int w, int h);
void canvas_free(Canvas *c);
void canvas_fill(Canvas *c, double x, double y, double w, double h, Rgb rgb);
void canvas_stroke(Canvas *c, double x, double y, double w, double h, Rgb rgb);
void canvas_line(Canvas *c, double x1, double y1, double x2, double y2, Rgb rgb);
void canvas_rounded(Canvas *c, double x, double y, double w, double h, double r,
                    const Rgb *fill, const Rgb *stroke);
void canvas_text(Canvas *c, double x, double y, double size, Rgb rgb, const char *s);
void canvas_text_bold(Canvas *c, double x, double y, double size, Rgb rgb, const char *s);
double canvas_text_width(Canvas *c, double size, const char *s);
void canvas_text_fit(Canvas *c, double x, double y, double size, Rgb rgb, const char *s, double max_width);
bool canvas_write_ppm(const Canvas *c, const char *path);
bool canvas_write_ppm_scaled(const Canvas *c, const char *path, int out_w, int out_h);

typedef bool (*GfxDrawFn)(Canvas *canvas, const GKey *key, void *context);
bool gfx_run_window(const char *title, int w, int h, GfxDrawFn draw, void *context);
bool gfx_decode_key_event(void *event, GKey *out);

#endif
