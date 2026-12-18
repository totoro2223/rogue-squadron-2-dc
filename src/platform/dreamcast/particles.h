// Sparks, smoke and glows: camera-facing sprites with the disc's own textures (effects.py, fx.r2x).
#pragma once
#include <stdint.h>

enum Fx { FX_GLOW, FX_SMOKE, FX_SPRITES };

void particles_load(void);   // once per run; without fx.r2x nothing is drawn
void particles_clear(void);  // a level starts

// A particle: it lives `life` seconds, moving at (vx, vy, vz) and growing `grow` metres a second.
void particle(Fx sprite, float x, float y, float z, float vx, float vy, float vz, float life, float size,
              float grow, uint32_t color);
// `count` sparks flying out of a point at up to `speed`, and `puffs` of smoke where it was.
void burst(float x, float y, float z, int count, float speed, float size, int puffs);
// A glow for this frame only: an engine, a bolt.
void glow(float x, float y, float z, float size, uint32_t color);

// A glow straight on the screen, over everything: the lens flare.
void screen_glow(float x, float y, float half, uint32_t color);

void particles_update(float dt);
// In the translucent list. The camera: place, and the sines and cosines of its yaw and pitch.
void particles_draw(float x, float y, float z, float sin_yaw, float cos_yaw, float sin_pitch, float cos_pitch);
