/* Framebuffer RGBA com CoreGraphics/CoreText e janela Cocoa chamada por C. */
#include "gfx.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <CoreText/CoreText.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <objc/objc.h>
#include <unistd.h>

static CFStringRef cfstring(const char *s) {
    return CFStringCreateWithBytes(kCFAllocatorDefault, (const UInt8 *)s, (CFIndex)strlen(s),
                                   kCFStringEncodingUTF8, false);
}

static bool starts_rtl(const char *s) {
    const char *p = s;
    while (*p) {
        uint32_t cp; p += utf8_decode(p, &cp);
        if (cp >= 'A' && cp <= 'Z') return false;
        if (cp >= 'a' && cp <= 'z') return false;
        if ((cp >= 0x0590 && cp <= 0x08FF) || (cp >= 0xFB1D && cp <= 0xFDFF) || (cp >= 0xFE70 && cp <= 0xFEFF)) return true;
        if (utf8_is_alnum(cp)) return false;
    }
    return false;
}

static void text_font(Canvas *c, double x, double y, double size, Rgb rgb, const char *s, const char *family, bool bold) {
    (void)bold;
    if (!s || !*s) return;
    char *rtl = NULL;
    if (starts_rtl(s)) {
        size_t n = strlen(s);
        rtl = (char *)malloc(n + 4);
        rtl[0] = (char)0xE2; rtl[1] = (char)0x80; rtl[2] = (char)0x8F;
        memcpy(rtl + 3, s, n + 1);
        s = rtl;
    }
    CFStringRef fam = cfstring(family);
    CTFontRef font = CTFontCreateWithName(fam, size, NULL);
    CFRelease(fam);
    CGColorRef color = CGColorCreateGenericRGB(rgb.r / 255.0, rgb.g / 255.0, rgb.b / 255.0, 1.0);
    const void *keys[2] = {kCTFontAttributeName, kCTForegroundColorAttributeName};
    const void *vals[2] = {font, color};
    CFDictionaryRef dict = CFDictionaryCreate(kCFAllocatorDefault, keys, vals, 2,
                                              &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFStringRef cs = cfstring(s);
    CFAttributedStringRef astr = CFAttributedStringCreate(kCFAllocatorDefault, cs, dict);
    CTLineRef line = CTLineCreateWithAttributedString(astr);
    double ascent = CTFontGetAscent(font);
    CGContextSetTextPosition((CGContextRef)c->ctx, x, (double)c->h - (y + ascent));
    CTLineDraw(line, (CGContextRef)c->ctx);
    CFRelease(line); CFRelease(astr); CFRelease(cs); CFRelease(dict); CFRelease(color); CFRelease(font);
    free(rtl);
}

Canvas *canvas_new(int w, int h) {
    if (w < 1) w = 1; if (h < 1) h = 1;
    Canvas *c = (Canvas *)calloc(1, sizeof(Canvas));
    if (!c) return NULL;
    c->w = w; c->h = h;
    c->buf = (unsigned char *)calloc((size_t)w * (size_t)h, 4);
    if (!c->buf) { free(c); return NULL; }
    CGColorSpaceRef space = CGColorSpaceCreateDeviceRGB();
    uint32_t info = (uint32_t)kCGImageAlphaPremultipliedLast | (uint32_t)kCGBitmapByteOrder32Big;
    CGContextRef ctx = CGBitmapContextCreate(c->buf, (size_t)w, (size_t)h, 8, (size_t)w * 4, space, info);
    if (!ctx) { CGColorSpaceRelease(space); free(c->buf); free(c); return NULL; }
    c->ctx = ctx; c->space = space;
    return c;
}

static void canvas_release(void *p) { if (p) CFRelease((CFTypeRef)p); }
void canvas_free(Canvas *c) {
    if (!c) return;
    canvas_release(c->ctx); canvas_release(c->space);
    free(c->buf); free(c);
}
static double flipped_y(Canvas *c, double top, double h) { return (double)c->h - (top + h); }
static CGRect rect_make(double x, double y, double w, double h) { return CGRectMake(x, y, w, h); }
void canvas_fill(Canvas *c, double x, double y, double w, double h, Rgb rgb) {
    CGContextSetRGBFillColor((CGContextRef)c->ctx, rgb.r / 255.0, rgb.g / 255.0, rgb.b / 255.0, 1.0);
    CGContextFillRect((CGContextRef)c->ctx, rect_make(x, flipped_y(c, y, h), w, h));
}
void canvas_stroke(Canvas *c, double x, double y, double w, double h, Rgb rgb) {
    CGContextSetRGBStrokeColor((CGContextRef)c->ctx, rgb.r / 255.0, rgb.g / 255.0, rgb.b / 255.0, 1.0);
    CGContextSetLineWidth((CGContextRef)c->ctx, 1.0);
    CGContextStrokeRect((CGContextRef)c->ctx, rect_make(x, flipped_y(c, y, h), w, h));
}
void canvas_line(Canvas *c, double x1, double y1, double x2, double y2, Rgb rgb) {
    CGContextSetRGBStrokeColor((CGContextRef)c->ctx, rgb.r / 255.0, rgb.g / 255.0, rgb.b / 255.0, 1.0);
    CGContextSetLineWidth((CGContextRef)c->ctx, 1.0);
    CGContextMoveToPoint((CGContextRef)c->ctx, x1, (double)c->h - y1);
    CGContextAddLineToPoint((CGContextRef)c->ctx, x2, (double)c->h - y2);
    CGContextStrokePath((CGContextRef)c->ctx);
}
void canvas_rounded(Canvas *c, double x, double y, double w, double h, double r,
                    const Rgb *fill, const Rgb *stroke) {
    CGPathRef path = CGPathCreateWithRoundedRect(rect_make(x, flipped_y(c, y, h), w, h), r, r, NULL);
    if (fill) {
        CGContextSetRGBFillColor((CGContextRef)c->ctx, fill->r / 255.0, fill->g / 255.0, fill->b / 255.0, 1.0);
        CGContextAddPath((CGContextRef)c->ctx, path); CGContextFillPath((CGContextRef)c->ctx);
    }
    if (stroke) {
        CGContextSetRGBStrokeColor((CGContextRef)c->ctx, stroke->r / 255.0, stroke->g / 255.0, stroke->b / 255.0, 1.0);
        CGContextSetLineWidth((CGContextRef)c->ctx, 1.0);
        CGContextAddPath((CGContextRef)c->ctx, path); CGContextStrokePath((CGContextRef)c->ctx);
    }
    CGPathRelease(path);
}
void canvas_text(Canvas *c, double x, double y, double size, Rgb rgb, const char *s) {
    text_font(c, x, y, size, rgb, s, "Menlo", false);
}
void canvas_text_bold(Canvas *c, double x, double y, double size, Rgb rgb, const char *s) {
    text_font(c, x, y, size, rgb, s, "Menlo-Bold", true);
}
double canvas_text_width(Canvas *c, double size, const char *s) {
    (void)c;
    if (!s || !*s) return 0.0;
    CFStringRef fam = cfstring("Menlo");
    CTFontRef font = CTFontCreateWithName(fam, size, NULL); CFRelease(fam);
    CGColorRef color = CGColorCreateGenericRGB(1.0, 1.0, 1.0, 1.0);
    const void *keys[2] = {kCTFontAttributeName, kCTForegroundColorAttributeName};
    const void *vals[2] = {font, color};
    CFDictionaryRef dict = CFDictionaryCreate(kCFAllocatorDefault, keys, vals, 2,
                                              &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFStringRef cs = cfstring(s);
    CFAttributedStringRef astr = CFAttributedStringCreate(kCFAllocatorDefault, cs, dict);
    CTLineRef line = CTLineCreateWithAttributedString(astr);
    double width = CTLineGetTypographicBounds(line, NULL, NULL, NULL);
    CFRelease(line); CFRelease(astr); CFRelease(cs); CFRelease(dict); CFRelease(color); CFRelease(font);
    return width;
}
void canvas_text_fit(Canvas *c, double x, double y, double size, Rgb rgb, const char *s, double max_width) {
    if (!s || max_width <= 0) return;
    if (canvas_text_width(c, size, s) <= max_width) { canvas_text(c, x, y, size, rgb, s); return; }
    size_t total = utf8_count(s);
    for (size_t count = total > 0 ? total - 1 : 0; count > 0; count--) {
        size_t bytes = utf8_offset(s, count);
        char *sub = (char *)malloc(bytes + 1);
        memcpy(sub, s, bytes); sub[bytes] = '\0';
        bool fits = canvas_text_width(c, size, sub) <= max_width;
        if (fits) { canvas_text(c, x, y, size, rgb, sub); free(sub); break; }
        free(sub);
    }
}
bool canvas_write_ppm(const Canvas *c, const char *path) {
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    bool ok = fprintf(f, "P6\n%d %d\n255\n", c->w, c->h) > 0;
    for (int i = 0; ok && i < c->w * c->h; i++) {
        unsigned char px[3] = {c->buf[i * 4], c->buf[i * 4 + 1], c->buf[i * 4 + 2]};
        ok = fwrite(px, 1, 3, f) == 3;
    }
    if (fclose(f) != 0) ok = false;
    return ok;
}
bool canvas_write_ppm_scaled(const Canvas *c, const char *path, int out_w, int out_h) {
    if (out_w < 1) out_w = 1; if (out_h < 1) out_h = 1;
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    bool ok = fprintf(f, "P6\n%d %d\n255\n", out_w, out_h) > 0;
    unsigned char *row = (unsigned char *)malloc((size_t)out_w * 3);
    for (int y = 0; ok && y < out_h; y++) {
        int sy = y * c->h / out_h;
        for (int x = 0; x < out_w; x++) {
            int sx = x * c->w / out_w;
            size_t k = ((size_t)sy * (size_t)c->w + (size_t)sx) * 4;
            row[x * 3] = c->buf[k]; row[x * 3 + 1] = c->buf[k + 1]; row[x * 3 + 2] = c->buf[k + 2];
        }
        if (fwrite(row, 3, (size_t)out_w, f) != (size_t)out_w) ok = false;
    }
    free(row); if (fclose(f) != 0) ok = false; return ok;
}

typedef unsigned long GfxNSInteger;

static id gfx_cls(const char *name) { return (id)objc_getClass(name); }
static SEL gfx_sel(const char *name) { return sel_registerName(name); }
static id gfx_m0(id o, const char *s) { return ((id (*)(id, SEL))objc_msgSend)(o, gfx_sel(s)); }
static void gfx_send0(id o, const char *s) { ((void (*)(id, SEL))objc_msgSend)(o, gfx_sel(s)); }
static void gfx_void_id(id o, const char *s, id a) { ((void (*)(id, SEL, id))objc_msgSend)(o, gfx_sel(s), a); }
static void gfx_void_nil(id o, const char *s) { ((void (*)(id, SEL, id))objc_msgSend)(o, gfx_sel(s), (id)NULL); }
static id gfx_nsstring(const char *s) {
    id o = gfx_m0(gfx_cls("NSString"), "alloc");
    return ((id (*)(id, SEL, const char *))objc_msgSend)(o, gfx_sel("initWithUTF8String:"), s);
}

typedef struct GfxImageInfo {
    Canvas *canvas;
} GfxImageInfo;

static id canvas_nsimage(Canvas *c) {
    CGDataProviderRef provider = CGDataProviderCreateWithData(NULL, c->buf, (size_t)c->w * (size_t)c->h * 4, NULL);
    uint32_t info = (uint32_t)kCGImageAlphaPremultipliedLast | (uint32_t)kCGBitmapByteOrder32Big;
    CGImageRef cg = CGImageCreate((size_t)c->w, (size_t)c->h, 8, 32, (size_t)c->w * 4,
                                  (CGColorSpaceRef)c->space, info, provider, NULL, false,
                                  kCGRenderingIntentDefault);
    id image = gfx_m0(gfx_cls("NSImage"), "alloc");
    CGSize size = CGSizeMake((double)c->w, (double)c->h);
    image = ((id (*)(id, SEL, CGImageRef, CGSize))objc_msgSend)(image, gfx_sel("initWithCGImage:size:"), cg, size);
    CGImageRelease(cg);
    CGDataProviderRelease(provider);
    return image;
}

static bool decode_key(id ev, GKey *out) {
    unsigned short code = ((unsigned short (*)(id, SEL))objc_msgSend)(ev, gfx_sel("keyCode"));
    unsigned long flags = ((unsigned long (*)(id, SEL))objc_msgSend)(ev, gfx_sel("modifierFlags"));
    memset(out, 0, sizeof(*out));
    switch (code) {
        case 36: case 76: out->kind = GKEY_ENTER; return true;
        case 51: case 117: out->kind = GKEY_BACKSPACE; return true;
        case 53: out->kind = GKEY_ESCAPE; return true;
        case 48: out->kind = GKEY_TAB; return true;
        default: break;
    }
    /* NSEvent não é uma NSString: o texto digitado está no NSString que
       -[NSEvent characters] devolve. Chamar UTF8String no evento aborta. */
    id characters = ((id (*)(id, SEL))objc_msgSend)(ev, gfx_sel("characters"));
    id ignoring = ((id (*)(id, SEL))objc_msgSend)(ev, gfx_sel("charactersIgnoringModifiers"));
    const char *text = characters
        ? ((const char *(*)(id, SEL))objc_msgSend)(characters, gfx_sel("UTF8String")) : NULL;
    const char *raw = ignoring
        ? ((const char *(*)(id, SEL))objc_msgSend)(ignoring, gfx_sel("UTF8String")) : NULL;
    if ((flags & (1UL << 20)) && raw && (raw[0] == 'q' || raw[0] == 'Q') && raw[1] == '\0') {
        out->kind = GKEY_QUIT; return true;
    }
    if (!text || !*text) return false;
    uint32_t cp = 0; size_t used = utf8_decode(text, &cp);
    if (!text[used]) { out->kind = GKEY_CHAR; out->ch = cp; return true; }
    return false;
}

/* Ponto de entrada de teste: eventos NSEvent sintéticos podem validar a
   descodificação sem pedir autorização de teclado do sistema. */
bool gfx_decode_key_event(void *event, GKey *out) {
    return decode_key((id)event, out);
}

bool gfx_run_window(const char *title, int w, int h, GfxDrawFn draw, void *context) {
    Canvas *canvas = canvas_new(w, h);
    if (!canvas) return false;
    if (!draw(canvas, NULL, context)) { canvas_free(canvas); return true; }
    id app = gfx_m0(gfx_cls("NSApplication"), "sharedApplication");
    /* Um modo de teste sem foco permite verificar a janela sem a trazer para
       a frente do utilizador; o duplo clique normal usa a política regular. */
    bool no_activate = getenv("IRIS_GFX_NO_ACTIVATE") != NULL;
    ((void (*)(id, SEL, GfxNSInteger))objc_msgSend)(app, gfx_sel("setActivationPolicy:"), no_activate ? 1 : 0);
    CGRect rect = CGRectMake(80.0, 80.0, (double)w, (double)h);
    id win = ((id (*)(id, SEL, CGRect, GfxNSInteger, GfxNSInteger, BOOL))objc_msgSend)(
        gfx_m0(gfx_cls("NSWindow"), "alloc"), gfx_sel("initWithContentRect:styleMask:backing:defer:"),
        rect, 7UL, 2UL, NO);
    id title_ns = gfx_nsstring(title ? title : "Iris");
    gfx_void_id(win, "setTitle:", title_ns);
    gfx_send0(title_ns, "release");
    id iv = ((id (*)(id, SEL, CGRect))objc_msgSend)(
        gfx_m0(gfx_cls("NSImageView"), "alloc"), gfx_sel("initWithFrame:"),
        CGRectMake(0.0, 0.0, (double)w, (double)h));
    gfx_void_id(win, "setContentView:", iv);
    gfx_void_nil(win, "makeKeyAndOrderFront:");
    if (!no_activate)
        ((void (*)(id, SEL, BOOL))objc_msgSend)(app, gfx_sel("activateIgnoringOtherApps:"), YES);

    id image = canvas_nsimage(canvas);
    gfx_void_id(iv, "setImage:", image);
    bool running = true;
    while (running) {
        id pool = gfx_m0(gfx_m0(gfx_cls("NSAutoreleasePool"), "alloc"), "init");
        id date = gfx_m0(gfx_cls("NSDate"), "distantPast");
        id ev = ((id (*)(id, SEL, GfxNSInteger, id, id, BOOL))objc_msgSend)(
            app, gfx_sel("nextEventMatchingMask:untilDate:inMode:dequeue:"),
            (GfxNSInteger)-1, date, (id)kCFRunLoopDefaultMode, YES);
        if (!ev) {
            usleep(6000);
        } else {
            GfxNSInteger type = ((GfxNSInteger (*)(id, SEL))objc_msgSend)(ev, gfx_sel("type"));
            if (type == 10) {
                GKey key;
                if (decode_key(ev, &key)) {
                    bool keep = draw(canvas, &key, context);
                    id next = canvas_nsimage(canvas);
                    gfx_void_id(iv, "setImage:", next);
                    ((void (*)(id, SEL))objc_msgSend)(image, gfx_sel("release"));
                    image = next;
                    gfx_void_nil(win, "displayIfNeeded");
                    if (!keep) running = false;
                }
            } else {
                gfx_void_id(app, "sendEvent:", ev);
            }
            BOOL visible = ((BOOL (*)(id, SEL))objc_msgSend)(win, gfx_sel("isVisible"));
            if (!visible) running = false;
        }
        ((void (*)(id, SEL))objc_msgSend)(pool, gfx_sel("drain"));
    }
    ((void (*)(id, SEL))objc_msgSend)(image, gfx_sel("release"));
    canvas_free(canvas);
    return true;
}

#else
Canvas *canvas_new(int w, int h) { (void)w; (void)h; return NULL; }
void canvas_free(Canvas *c) { (void)c; }
void canvas_fill(Canvas *c, double x, double y, double w, double h, Rgb r) { (void)c; (void)x; (void)y; (void)w; (void)h; (void)r; }
void canvas_stroke(Canvas *c, double x, double y, double w, double h, Rgb r) { (void)c; (void)x; (void)y; (void)w; (void)h; (void)r; }
void canvas_line(Canvas *c, double a, double b, double x, double y, Rgb r) { (void)c; (void)a; (void)b; (void)x; (void)y; (void)r; }
void canvas_rounded(Canvas *c, double x, double y, double w, double h, double r, const Rgb *f, const Rgb *s) { (void)c; (void)x; (void)y; (void)w; (void)h; (void)r; (void)f; (void)s; }
void canvas_text(Canvas *c, double x, double y, double s, Rgb r, const char *t) { (void)c; (void)x; (void)y; (void)s; (void)r; (void)t; }
void canvas_text_bold(Canvas *c, double x, double y, double s, Rgb r, const char *t) { (void)c; (void)x; (void)y; (void)s; (void)r; (void)t; }
double canvas_text_width(Canvas *c, double s, const char *t) { (void)c; (void)s; (void)t; return 0.0; }
void canvas_text_fit(Canvas *c, double x, double y, double s, Rgb r, const char *t, double m) { (void)c; (void)x; (void)y; (void)s; (void)r; (void)t; (void)m; }
bool canvas_write_ppm(const Canvas *c, const char *p) { (void)c; (void)p; return false; }
bool canvas_write_ppm_scaled(const Canvas *c, const char *p, int w, int h) { (void)c; (void)p; (void)w; (void)h; return false; }
bool gfx_run_window(const char *t, int w, int h, GfxDrawFn d, void *x) { (void)t; (void)w; (void)h; (void)d; (void)x; return false; }
#endif
