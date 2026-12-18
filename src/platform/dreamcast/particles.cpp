#include "particles.h"
#include "sh4.h"

#include <kos.h>
#include <malloc.h>
#include <math.h>
#include <stdlib.h>

#define SIDE 64
#define FRAME_BYTES (SIDE * SIDE * 2)
#define SMOKE_FRAMES 4
#define MAX_LASTING 256
#define MAX_GLOWS 128
#define FOCAL 480.0f  // as in game.cpp

struct Particle {
    float x, y, z, vx, vy, vz, age, life, size, grow;
    uint32_t color;
    Fx sprite;
};

static Particle lasting[MAX_LASTING], glows[MAX_GLOWS];
static int next_slot, glow_count;
static pvr_poly_hdr_t headers[1 + SMOKE_FRAMES], over;  // over: the glow without depth test
static bool loaded;

void particles_load(void) {
    static bool done;
    if (done) return;
    done = true;
    file_t f = fs_open("/cd/fx.r2x", O_RDONLY);
    uint8_t* pixels = (uint8_t*)memalign(32, FRAME_BYTES);
    uint8_t* video = (uint8_t*)pvr_mem_malloc(FRAME_BYTES * (1 + SMOKE_FRAMES));
    loaded = f >= 0 && pixels && video;
    for (int i = 0; loaded && i <= SMOKE_FRAMES; i++) {
        loaded = fs_read(f, pixels, FRAME_BYTES) == FRAME_BYTES;
        pvr_txr_load_ex(pixels, video + i * FRAME_BYTES, SIDE, SIDE, PVR_TXRLOAD_16BPP);
        pvr_poly_cxt_t cxt;
        // the glow is light: RGB565 added on top. Smoke covers: ARGB4444, blended.
        pvr_poly_cxt_txr(&cxt, PVR_LIST_TR_POLY, (i ? PVR_TXRFMT_ARGB4444 : PVR_TXRFMT_RGB565) | PVR_TXRFMT_TWIDDLED,
                         SIDE, SIDE, video + i * FRAME_BYTES, PVR_FILTER_BILINEAR);
        cxt.gen.culling = PVR_CULLING_NONE;
        cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
        cxt.blend.src = PVR_BLEND_SRCALPHA;
        cxt.blend.dst = i ? PVR_BLEND_INVSRCALPHA : PVR_BLEND_ONE;
        pvr_poly_compile(&headers[i], &cxt);
        if (i) continue;
        cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
        pvr_poly_compile(&over, &cxt);
    }
    if (f >= 0) fs_close(f);
    free(pixels);
}

void particles_clear(void) {
    for (Particle& p : lasting) p.life = 0;
    glow_count = 0;
}

void particle(Fx sprite, float x, float y, float z, float vx, float vy, float vz, float life, float size,
              float grow, uint32_t color) {
    lasting[next_slot] = {x, y, z, vx, vy, vz, 0, life, size, grow, color, sprite};
    next_slot = (next_slot + 1) % MAX_LASTING;  // the oldest goes
}

static float spread(float by) {
    return (rand() % 2001 - 1000) * 0.001f * by;
}

void burst(float x, float y, float z, int count, float speed, float size, int puffs) {
    for (int i = 0; i < count; i++)
        particle(FX_GLOW, x, y, z, spread(speed), spread(speed), spread(speed), 0.35f + spread(0.2f) + 0.2f, size,
                 -size, i & 1 ? 0xFFFFC040 : 0xFFFF8020);
    for (int i = 0; i < puffs; i++)
        particle(FX_SMOKE, x + spread(size * 2), y + spread(size * 2), z + spread(size * 2), spread(speed * 0.1f),
                 spread(speed * 0.1f) + 2, spread(speed * 0.1f), 1.6f + spread(0.4f), size * 3, size * 4, 0xC0808080);
}

void glow(float x, float y, float z, float size, uint32_t color) {
    if (glow_count < MAX_GLOWS) glows[glow_count++] = {x, y, z, 0, 0, 0, 0, 1, size, 0, color, FX_GLOW};
}

void particles_update(float dt) {
    for (Particle& p : lasting) {
        if (p.age >= p.life) continue;
        p.age += dt;
        p.x += p.vx * dt, p.y += p.vy * dt, p.z += p.vz * dt;
        p.size += p.grow * dt;
    }
}

static void corner(float x, float y, float inv, float u, float v, uint32_t argb, bool end) {
    pvr_vertex_t* out = (pvr_vertex_t*)pvr_dr_target();
    out->flags = end ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX;
    out->x = x, out->y = y, out->z = inv;
    out->u = u, out->v = v;
    out->argb = argb, out->oargb = 0;
    pvr_dr_commit(out);
}

void screen_glow(float x, float y, float half, uint32_t color) {
    if (!loaded) return;
    pvr_prim(&over, sizeof(over));
    corner(x - half, y + half, 10, 0, 1, color, false);
    corner(x - half, y - half, 10, 0, 0, color, false);
    corner(x + half, y + half, 10, 1, 1, color, false);
    corner(x + half, y - half, 10, 1, 0, color, true);
}

// XMTRX holds the screen matrix: one ftrv and one fsrra per particle.
static void draw_one(const Particle& p, int& bound) {
    const float left = 1 - p.age / p.life;
    if (p.size <= 0) return;
    float x = p.x, y = p.y, z = p.z;
    mat_trans_single3_nodiv(x, y, z);
    if (z < 2.0f) return;
    const float inv = rcp(z), half = fminf(FOCAL * p.size * inv, 240.0f);
    x *= inv, y *= inv;
    if (half < 0.7f || x + half < 0 || x - half > 640 || y + half < 0 || y - half > 480) return;
    const int header = p.sprite == FX_GLOW ? 0 : 1 + (int)((1 - left) * (SMOKE_FRAMES - 1));
    if (header != bound) {
        pvr_prim(&headers[header], sizeof(headers[header]));
        bound = header;
    }
    const uint32_t alpha = (uint32_t)((p.color >> 24) * left);
    const uint32_t argb = (p.color & 0x00FFFFFF) | alpha << 24;
    corner(x - half, y + half, inv, 0, 1, argb, false);
    corner(x - half, y - half, inv, 0, 0, argb, false);
    corner(x + half, y + half, inv, 1, 1, argb, false);
    corner(x + half, y - half, inv, 1, 0, argb, true);
}

void particles_draw(float x, float y, float z, float sy, float cy, float sp, float cp) {
    if (!loaded) {
        glow_count = 0;
        return;
    }
    // world to camera (right, up, ahead) as to_camera does, then to the screen
    const float right[3] = {-cy, sy * sp, sy * cp}, up[3] = {0, cp, -sp}, ahead[3] = {sy, cy * sp, cy * cp};
    float moved[3];
    for (int i = 0; i < 3; i++) moved[i] = -(right[i] * x + up[i] * y + ahead[i] * z);
    static matrix_t screen __attribute__((aligned(32)));
    sh4_screen_matrix(&screen, right, up, ahead, moved, FOCAL, FOCAL, 320, 240);
    int bound = -1;
    mat_load(&screen);
    for (const Particle& p : lasting)
        if (p.age < p.life) {
            const int before = bound;
            draw_one(p, bound);
            if (bound != before) mat_load(&screen);  // pvr_prim may use the matrix registers
        }
    for (int i = 0; i < glow_count; i++) {
        const int before = bound;
        draw_one(glows[i], bound);
        if (bound != before) mat_load(&screen);
    }
    glow_count = 0;
}
