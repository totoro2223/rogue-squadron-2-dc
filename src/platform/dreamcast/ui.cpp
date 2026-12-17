#include "ui.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define ATLAS_W 512
#define ATLAS_H 128
#define GLYPH_W 12
#define GLYPH_H 24
#define PER_ROW (ATLAS_W / GLYPH_W)

static pvr_ptr_t atlas;
static pvr_poly_hdr_t flat[2], glyphs[2];  // [translucent]
static bool translucent;
static int last;  // the header sent last: 0 none, 1 flat, 2 glyphs
static float layer;  // depth of what is drawn next: later is in front

static void vertex(float x, float y, float z, float u, float v, uint32_t argb, bool end) {
    pvr_vertex_t out = {};
    out.flags = end ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX;
    out.x = x;
    out.y = y;
    out.z = z;
    out.u = u;
    out.v = v;
    out.argb = argb;
    pvr_prim(&out, sizeof(out));
}

static void load_art(void);
static void load_font(void);

void ui_init(void) {
    if (atlas) return;
    static uint16_t pixels[ATLAS_W * ATLAS_H] __attribute__((aligned(32)));
    memset(pixels, 0, sizeof(pixels));
    for (int i = 0; i < 95; i++) {
        const char one[2] = {(char)(32 + i), 0};
        bfont_draw_str_ex(pixels + (i / PER_ROW) * GLYPH_H * ATLAS_W + (i % PER_ROW) * GLYPH_W, ATLAS_W, 0xFFFF,
                          0x7FFF, 16, false, one);  // clear but white, so that the filter does not darken the edges
    }
    atlas = pvr_mem_malloc(sizeof(pixels));
    if (!atlas) return;
    pvr_txr_load(pixels, atlas, sizeof(pixels));
    for (int list = 0; list < 2; list++) {
        pvr_poly_cxt_t cxt;
        const pvr_list_t kind = list ? PVR_LIST_TR_POLY : PVR_LIST_OP_POLY;
        pvr_poly_cxt_col(&cxt, kind);
        cxt.gen.culling = PVR_CULLING_NONE;
        pvr_poly_compile(&flat[list], &cxt);
        pvr_poly_cxt_txr(&cxt, kind, PVR_TXRFMT_ARGB1555 | PVR_TXRFMT_NONTWIDDLED, ATLAS_W, ATLAS_H, atlas,
                         PVR_FILTER_BILINEAR);
        cxt.gen.culling = PVR_CULLING_NONE;
        pvr_poly_compile(&glyphs[list], &cxt);
    }
    load_art();
    load_font();
}

void ui_begin(bool tr) {
    translucent = tr;
    last = 0;
    layer = tr ? 30 : 10;  // menus put a 3D model between the two (z about 12 to 16)
}

void ui_box(float x0, float y0, float x1, float y1, uint32_t argb) {
    if (!atlas) return;
    if (last != 1) pvr_prim(&flat[translucent], sizeof(pvr_poly_hdr_t)), last = 1;
    layer += 0.002f;
    vertex(x0, y1, layer, 0, 0, argb, false);
    vertex(x0, y0, layer, 0, 0, argb, false);
    vertex(x1, y1, layer, 0, 0, argb, false);
    vertex(x1, y0, layer, 0, 0, argb, true);
}

float ui_width(float scale, const char* text) { return strlen(text) * GLYPH_W * scale; }

float ui_text(float x, float y, uint32_t argb, float scale, const char* fmt, ...) {
    char line[96];
    va_list args;
    va_start(args, fmt);
    vsnprintf(line, sizeof(line), fmt, args);
    va_end(args);
    if (!atlas) return x;
    if (last != 2) pvr_prim(&glyphs[translucent], sizeof(pvr_poly_hdr_t)), last = 2;
    const float w = GLYPH_W * scale, h = GLYPH_H * scale, inset = 0.3f;
    // the BIOS font has thin strokes: a second pass, a pixel over, makes it bolder
    const float from = x;
    for (int pass = 0, passes = scale >= 0.55f ? 2 : 1; pass < passes; pass++) {
    layer += 0.002f;
    const float shift = pass ? scale * 0.6f : 0;
    x = from;
    for (const char* c = line; *c; c++, x += w) {
        const int i = *c - 32;
        if (i <= 0 || i >= 95) continue;  // a space is just an advance
        const float u0 = ((i % PER_ROW) * GLYPH_W + inset) / ATLAS_W, u1 = ((i % PER_ROW + 1) * GLYPH_W - inset) / ATLAS_W;
        const float v0 = ((i / PER_ROW) * GLYPH_H + inset) / ATLAS_H, v1 = ((i / PER_ROW + 1) * GLYPH_H - inset) / ATLAS_H;
        vertex(x + shift, y + h, layer, u0, v1, argb, false);
        vertex(x + shift, y, layer, u0, v0, argb, false);
        vertex(x + w + shift, y + h, layer, u1, v1, argb, false);
        vertex(x + w + shift, y, layer, u1, v0, argb, true);
    }
    }
    return x;
}

// ---------------------------------------------------------------- the game's art

struct Art {
    uint16_t w, h, tw, th;
    pvr_poly_hdr_t hdr[2];
};
static Art art[SP_COUNT];
static bool have_art;
static pvr_ptr_t title_txr;
static pvr_poly_hdr_t title_hdr;

static void load_art(void) {
    file_t f = fs_open("/cd/ui.r2u", O_RDONLY);
    if (f < 0) return;
    const size_t size = fs_total(f);
    uint8_t* data = (uint8_t*)memalign(32, size);
    have_art = data && fs_read(f, data, size) == (ssize_t)size && !memcmp(data, "R2UI", 4)
            && *(uint32_t*)(data + 4) == SP_COUNT;
    fs_close(f);
    for (int i = 0; have_art && i < SP_COUNT; i++) {
        const uint8_t* e = data + 8 + 12 * i;
        Art& a = art[i];
        a.w = *(const uint16_t*)e;
        a.h = *(const uint16_t*)(e + 2);
        a.tw = *(const uint16_t*)(e + 4);
        a.th = *(const uint16_t*)(e + 6);
        const size_t bytes = (size_t)a.tw * a.th * 2;
        pvr_ptr_t at = pvr_mem_malloc(bytes);
        if (!at) { have_art = false; break; }
        pvr_txr_load(data + *(const uint32_t*)(e + 8), at, bytes);
        for (int list = 0; list < 2; list++) {
            pvr_poly_cxt_t cxt;
            pvr_poly_cxt_txr(&cxt, list ? PVR_LIST_TR_POLY : PVR_LIST_OP_POLY,
                             PVR_TXRFMT_ARGB4444 | PVR_TXRFMT_NONTWIDDLED, a.tw, a.th, at, PVR_FILTER_BILINEAR);
            cxt.gen.culling = PVR_CULLING_NONE;
            pvr_poly_compile(&a.hdr[list], &cxt);
        }
    }
    free(data);
    printf("red_two_dc: interface art %s\n", have_art ? "loaded" : "MISSING");
}

bool ui_have_art(void) { return have_art; }

void ui_sprite_size(Sprite s, float* w, float* h) {
    *w = art[s].w;
    *h = art[s].h;
}

void ui_sprite_part(Sprite s, float sx, float sy, float sw, float sh, float x, float y, float w, float h,
                    uint32_t argb) {
    if (!have_art) return;
    const Art& a = art[s];
    pvr_prim(&a.hdr[translucent], sizeof(pvr_poly_hdr_t));
    last = 0;
    layer += 0.002f;
    const float u0 = (sx + 0.25f) / a.tw, u1 = (sx + sw - 0.25f) / a.tw;
    const float v0 = (sy + 0.25f) / a.th, v1 = (sy + sh - 0.25f) / a.th;
    vertex(x, y + h, layer, u0, v1, argb, false);
    vertex(x, y, layer, u0, v0, argb, false);
    vertex(x + w, y + h, layer, u1, v1, argb, false);
    vertex(x + w, y, layer, u1, v0, argb, true);
}

void ui_sprite(Sprite s, float x, float y, float w, float h, uint32_t argb) {
    ui_sprite_part(s, 0, 0, art[s].w, art[s].h, x, y, w, h, argb);
}

#define DIGIT_W 27
float ui_digits_width(float h, int value, int min_digits) {
    int n = 1;
    for (int v = value < 0 ? -value : value; v >= 10; v /= 10) n++;
    return (n > min_digits ? n : min_digits) * h * DIGIT_W / art[SP_NUMBERS].h;
}

float ui_digits(float x, float y, float h, uint32_t argb, int value, int min_digits) {
    if (!have_art) return x;
    if (value < 0) value = 0;
    char text[12];
    snprintf(text, sizeof(text), "%0*d", min_digits, value);
    const float w = h * DIGIT_W / art[SP_NUMBERS].h;
    for (const char* c = text; *c; c++, x += w) {
        const int d = (*c - '0' + 9) % 10;  // the strip reads 1 2 3 ... 9 0
        ui_sprite_part(SP_NUMBERS, d * DIGIT_W, 0, DIGIT_W, art[SP_NUMBERS].h, x, y, w, h, argb);
    }
    return x;
}

bool ui_title_load(void) {
    if (title_txr) return true;
    file_t f = fs_open("/cd/title.r2b", O_RDONLY);
    if (f < 0) return false;
    static const size_t BYTES = 1024 * 512 * 2, CHUNK = 64 * 1024;
    title_txr = pvr_mem_malloc(BYTES);
    uint8_t* chunk = (uint8_t*)memalign(32, CHUNK);
    bool ok = title_txr && chunk;
    for (size_t at = 0; ok && at < BYTES; at += CHUNK) {
        ok = fs_read(f, chunk, CHUNK) == (ssize_t)CHUNK;
        if (ok) pvr_txr_load(chunk, (uint8_t*)title_txr + at, CHUNK);
    }
    fs_close(f);
    free(chunk);
    if (!ok) {
        ui_title_free();
        return false;
    }
    pvr_poly_cxt_t cxt;
    pvr_poly_cxt_txr(&cxt, PVR_LIST_OP_POLY, PVR_TXRFMT_RGB565 | PVR_TXRFMT_NONTWIDDLED, 1024, 512, title_txr,
                     PVR_FILTER_BILINEAR);
    cxt.gen.culling = PVR_CULLING_NONE;
    pvr_poly_compile(&title_hdr, &cxt);
    return true;
}

void ui_title_draw(void) {
    if (!title_txr) return;
    pvr_prim(&title_hdr, sizeof(title_hdr));
    last = 0;
    const float u1 = 639.5f / 1024, v1 = 449.5f / 512;  // the picture is 640 x 450, stretched to the screen
    vertex(0, 480, 1, 0, v1, 0xFFFFFFFF, false);
    vertex(0, 0, 1, 0, 0, 0xFFFFFFFF, false);
    vertex(640, 480, 1, u1, v1, 0xFFFFFFFF, false);
    vertex(640, 0, 1, u1, 0, 0xFFFFFFFF, true);
}

void ui_title_free(void) {
    if (title_txr) pvr_mem_free(title_txr);
    title_txr = nullptr;
}

// ---------------------------------------------------------------- the game's typeface

struct Glyph {
    uint16_t x, y, w, h;
    uint8_t top, adv;
    int8_t lead;
};
static Glyph glyph[256];
static bool have_font;
static pvr_poly_hdr_t font_hdr[2];
static const float FONT_SCALE = 0.8f;  // a 24 pixel line is 30 pixels of capital in the file

static void load_font(void) {
    file_t f = fs_open("/cd/font.r2f", O_RDONLY);
    if (f < 0) return;
    const size_t size = fs_total(f);
    uint8_t* data = (uint8_t*)memalign(32, size);
    bool ok = data && fs_read(f, data, size) == (ssize_t)size;
    fs_close(f);
    if (!ok) { free(data); return; }
    const uint32_t count = *(uint32_t*)data;
    const uint8_t* e = data + 4;
    for (uint32_t i = 0; i < count; i++, e += 14) {
        const int code = *(const uint16_t*)e;
        if (code > 255) continue;
        Glyph& g = glyph[code];
        g.x = *(const uint16_t*)(e + 2);
        g.y = *(const uint16_t*)(e + 4);
        g.w = *(const uint16_t*)(e + 6);
        g.h = *(const uint16_t*)(e + 8);
        g.top = e[10];
        g.lead = (int8_t)e[11];
        g.adv = e[12];
    }
    const size_t bytes = 1024 * 256 * 2;
    pvr_ptr_t at = pvr_mem_malloc(bytes);
    if (at) {
        pvr_txr_load(e, at, bytes);
        for (int list = 0; list < 2; list++) {
            pvr_poly_cxt_t cxt;
            pvr_poly_cxt_txr(&cxt, list ? PVR_LIST_TR_POLY : PVR_LIST_OP_POLY,
                             PVR_TXRFMT_ARGB4444 | PVR_TXRFMT_NONTWIDDLED, 1024, 256, at, PVR_FILTER_BILINEAR);
            cxt.gen.culling = PVR_CULLING_NONE;
            pvr_poly_compile(&font_hdr[list], &cxt);
        }
        have_font = true;
        glyph[' '].adv = glyph['!'].adv;
    }
    free(data);
    printf("red_two_dc: game font %s\n", have_font ? "loaded" : "MISSING");
}

float ui_game_width(float scale, const char* text) {
    if (!have_font) return ui_width(scale, text);
    float w = 0;
    for (const char* c = text; *c; c++) w += glyph[(uint8_t)*c].adv * scale * FONT_SCALE;
    return w;
}

float ui_game_text(float x, float y, uint32_t argb, float scale, const char* fmt, ...) {
    char line[96];
    va_list args;
    va_start(args, fmt);
    vsnprintf(line, sizeof(line), fmt, args);
    va_end(args);
    if (!have_font) return ui_text(x, y, argb, scale, "%s", line);
    pvr_prim(&font_hdr[translucent], sizeof(pvr_poly_hdr_t));
    last = 0;
    layer += 0.002f;
    const float s = scale * FONT_SCALE;
    for (const char* c = line; *c; c++) {
        const Glyph& g = glyph[(uint8_t)*c];
        if (g.w) {
            const float gx = x - g.lead * s, gy = y + (30 - g.top) * s;
            const float u0 = (g.x + 0.25f) / 1024, u1 = (g.x + g.w - 0.25f) / 1024;
            const float v0 = (g.y + 0.25f) / 256, v1 = (g.y + g.h - 0.25f) / 256;
            vertex(gx, gy + g.h * s, layer, u0, v1, argb, false);
            vertex(gx, gy, layer, u0, v0, argb, false);
            vertex(gx + g.w * s, gy + g.h * s, layer, u1, v1, argb, false);
            vertex(gx + g.w * s, gy, layer, u1, v0, argb, true);
        }
        x += g.adv * s;
    }
    return x;
}

static float loading_shown = -1;

void ui_loading_end(void) {
    loading_shown = -1;
}

void ui_loading(float progress, const char* what) {
    // reaches the asked progress in a few frames, so the bar slides instead of jumping
    if (loading_shown < 0) loading_shown = 0;
    const float to = progress < 0 ? 0 : progress > 1 ? 1 : progress;
    for (int i = 0; i < 6; i++) {
        loading_shown += (to - loading_shown) * 0.3f + 0.002f;
        if (loading_shown > to) loading_shown = to;
        const float now = (float)(timer_ms_gettime64() % 100000) * 0.06f;  // animation phase, in frames
        pvr_wait_ready();
        pvr_scene_begin();
        pvr_list_begin(PVR_LIST_OP_POLY);
        ui_begin(false);
        ui_box(0, 0, 640, 480, 0xFF05080F);
        pvr_list_finish();
        pvr_list_begin(PVR_LIST_TR_POLY);
        ui_begin(true);
        const float x0 = 120, x1 = 520, y0 = 330, y1 = 354;
        const char* title = "CARGANDO";
        ui_game_text(320 - ui_game_width(1.1f, title) / 2, 250, 0xFFFFFFFF, 1.1f, "%s", title);
        if (what && *what) ui_game_text(320 - ui_game_width(0.6f, what) / 2, 296, 0xFFA0B0C8, 0.6f, "%s", what);
        ui_box(x0 - 4, y0 - 4, x1 + 4, y1 + 4, 0xFF5A6A88);
        ui_box(x0, y0, x1, y1, 0xFF0A1020);
        const float w = (x1 - x0) * loading_shown;
        if (w > 0) {
            ui_box(x0, y0, x0 + w, y1, 0xFFC08010);
            ui_box(x0, y0, x0 + w, y0 + 8, 0xFFE8B040);
            // a shine that crosses the filled part
            const float s = fmodf(now * 5, w + 60) - 30;
            const float a = fmaxf(x0, x0 + s), b = fminf(x0 + w, x0 + s + 30);
            if (b > a) ui_box(a, y0, b, y1, 0x60FFFFFF);
        }
        ui_game_text(320 - 20, y1 + 14, 0xFFC0C8D0, 0.6f, "%d%%", (int)(loading_shown * 100 + 0.5f));
        pvr_list_finish();
        pvr_scene_finish();
        if (loading_shown >= to) break;
    }
}
