// 2D drawing for the HUD, the menus and the debug overlay: boxes and text from a
// glyph atlas (the BIOS font, drawn once), so a line of text costs no upload.
#pragma once
#include <kos.h>

void ui_init(void);  // once, after pvr_init
// Starts a 2D pass inside the opaque (false) or translucent (true) list.
void ui_begin(bool translucent);
void ui_box(float x0, float y0, float x1, float y1, uint32_t argb);
// Characters are 12 x 24 at scale 1. Returns the x after the text.
float ui_text(float x, float y, uint32_t argb, float scale, const char* fmt, ...) __attribute__((format(printf, 5, 6)));
float ui_width(float scale, const char* text);

// The game's own interface art (ui.r2u, from tools/dreamcast/ui_assets.py).
// The order is that of SPRITES in the tool.
enum Sprite { SP_NUMBERS, SP_RING, SP_RADAR, SP_RADAR_ARC, SP_BLIP, SP_CROSS, SP_CROSS_L, SP_CROSS_R, SP_LOCK_L,
              SP_LOCK_S, SP_MARK, SP_START, SP_OPTIONS, SP_COUNT };
bool ui_have_art(void);
void ui_sprite_size(Sprite s, float* w, float* h);
void ui_sprite(Sprite s, float x, float y, float w, float h, uint32_t argb);
// A part of it, in pixels of the original.
void ui_sprite_part(Sprite s, float sx, float sy, float sw, float sh, float x, float y, float w, float h, uint32_t argb);
// Digits of the game's italic font, h pixels tall. Returns the x after them.
float ui_digits(float x, float y, float h, uint32_t argb, int value, int min_digits);
float ui_digits_width(float h, int value, int min_digits);
// The title picture: loaded when asked (1 MB of video memory), drawn in the opaque list.
bool ui_title_load(void);
void ui_title_draw(void);
void ui_title_free(void);

// A whole frame of the loading screen: the bar follows progress (0 to 1) a step at a time, with a
// moving shine, so it keeps moving whatever the pace of the loading. ui_loading_end() ends it.
void ui_loading(float progress, const char* what);
void ui_loading_end(void);

// Text in the game's own typeface (font.r2f): scale 1 is a 24 pixel line.
// ASCII and Latin-1 are there. Falls back to the BIOS font without the file.
float ui_game_text(float x, float y, uint32_t argb, float scale, const char* fmt, ...)
    __attribute__((format(printf, 5, 6)));
float ui_game_width(float scale, const char* text);
