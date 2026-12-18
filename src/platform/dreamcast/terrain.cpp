// The ground of a level with relief: its height field in chunks of 16x16 cells,
// coarser with distance, with skirts to hide the seams between levels of detail.
// The ground has one colour per level, baked light and a detail texture made here (the game's
// own ground is a blend of maps that this port does not read yet).
// ponytail: four generated textures, one per kind of ground.
#include "terrain.h"
#include "sh4.h"
#include "lights.h"

#include <dc/matrix.h>
#include <math.h>
#include <string.h>

#define CHUNK 16
#define NEAR_Z 4.0f
#define FAR_Z 1500.0f
#define FOCAL 440.0f

#define TEX 64
#define TEX_METRES 40.0f  // of ground to a repeat of the texture

struct View {  // a vertex in camera space
    float right, up, fwd;
    uint32_t argb;
    float u, v;
};

static int period_x, period_z, width;  // cells before it repeats; points in a row
static float cell, height_step, lift;
static const int8_t* heights;
static const uint8_t* light;
static uint32_t shade[256], haze, zenith;
static pvr_poly_hdr_t ground_hdr, sky_hdr;
static pvr_ptr_t detail_texture;
static float cam_x, cam_y, cam_z;
static int chunks_x, chunks_z;     // chunks before the field repeats
static int8_t low_of[64 * 64], high_of[64 * 64];  // height range of each, in steps

static float cam_sy, cam_cy, cam_sp, cam_cp;
static unsigned triangles;

static int wrapped(int i, int period) {
    i %= period;
    return i < 0 ? i + period : i;
}

static int at(int x, int z) { return wrapped(z, period_z) * width + wrapped(x, period_x); }

float terrain_height(float x, float z) {
    if (!heights) return -1e9f;
    const float fx = x / cell, fz = z / cell;
    const int c = (int)floorf(fx), r = (int)floorf(fz);
    const float u = fx - c, v = fz - r;
    return ((heights[at(c, r)] * (1 - u) + heights[at(c + 1, r)] * u) * (1 - v)
            + (heights[at(c, r + 1)] * (1 - u) + heights[at(c + 1, r + 1)] * u) * v) * height_step + lift;
}

void terrain_free(void) {
    heights = nullptr;
    if (!detail_texture) return;
    pvr_wait_render_done();
    pvr_mem_free(detail_texture);
    detail_texture = nullptr;
}

// Value noise that repeats every `period` lattice points.
static float lattice(int x, int y, int period, int seed) {
    x = (x % period + period) % period;
    y = (y % period + period) % period;
    uint32_t h = (uint32_t)(x * 374761393 + y * 668265263 + seed * 144665);
    h = (h ^ (h >> 13)) * 1274126177u;
    return (float)((h ^ (h >> 16)) & 0xFFFF) / 65535.0f;
}

static float noise(float x, float y, int period, int seed) {
    const int ix = (int)floorf(x), iy = (int)floorf(y);
    float fx = x - ix, fy = y - iy;
    fx = fx * fx * (3 - 2 * fx);
    fy = fy * fy * (3 - 2 * fy);
    const float a = lattice(ix, iy, period, seed), b = lattice(ix + 1, iy, period, seed);
    const float c = lattice(ix, iy + 1, period, seed), d = lattice(ix + 1, iy + 1, period, seed);
    return (a + (b - a) * fx) + ((c + (d - c) * fx) - (a + (b - a) * fx)) * fy;
}

// Grey, 0.55..1: it multiplies the colour of the ground.
static void make_detail(uint16_t* out, int kind) {
    for (int y = 0; y < TEX; y++)
        for (int x = 0; x < TEX; x++) {
            const float fx = x / (float)TEX, fy = y / (float)TEX;
            const float n1 = noise(fx * 4, fy * 4, 4, 1), n2 = noise(fx * 16, fy * 16, 16, 2), n3 = noise(fx * 32, fy * 32, 32, 3);
            float lum;
            if (kind == 0) {  // sand: ripples along a wavering line, and grains
                lum = 0.84f + 0.10f * sinf(6.2832f * (fy * 6 + n1 * 1.5f)) + 0.08f * (n3 - 0.5f);
            } else if (kind == 1) {  // snow: soft drifts
                lum = 0.90f + 0.10f * (n1 - 0.5f) * 2 + 0.05f * (n2 - 0.5f);
            } else if (kind == 2) {  // grass: speckle and patches
                lum = 0.62f + 0.22f * n1 + 0.30f * (n3 - 0.3f) * (0.5f + n2);
            } else {  // rock: cracks where two cells meet
                float best = 9, second = 9;
                for (int j = -1; j <= 1; j++)
                    for (int i = -1; i <= 1; i++) {
                        const int cx = (int)(fx * 8) + i, cy = (int)(fy * 8) + j;
                        const float px = cx + lattice(cx, cy, 8, 7), py = cy + lattice(cx, cy, 8, 8);
                        const float d = hypotf(fx * 8 - px, fy * 8 - py);
                        if (d < best) second = best, best = d;
                        else if (d < second) second = d;
                    }
                lum = 0.60f + 0.28f * n2 + 0.12f * fminf((second - best) * 4, 1.0f) - 0.18f * (second - best < 0.08f);
            }
            lum = fminf(fmaxf(lum, 0.4f), 1.0f);
            const int g = (int)(lum * 255);
            out[y * TEX + x] = (g >> 3) << 11 | (g >> 2) << 5 | g >> 3;
        }
}

static uint32_t tone(uint32_t rgb, int by) {  // 0..255
    return 0xFF000000 | ((rgb >> 16 & 255) * by / 255) << 16 | ((rgb >> 8 & 255) * by / 255) << 8
        | ((rgb & 255) * by / 255);
}

bool terrain_set(const void* points, int w, int d, float size, float step, float up, const TerrainLook& look) {
    if (w <= CHUNK || d <= CHUNK || w > 1025 || d > 1025) return false;
    width = w;
    period_x = w - 1;
    period_z = d - 1;
    cell = size;
    height_step = step;
    lift = up;
    heights = (const int8_t*)points;
    light = (const uint8_t*)points + w * d;
    chunks_x = (period_x + CHUNK - 1) / CHUNK;
    chunks_z = (period_z + CHUNK - 1) / CHUNK;
    if (chunks_x > 64 || chunks_z > 64) return false;
    for (int cz = 0; cz < chunks_z; cz++)
        for (int cx = 0; cx < chunks_x; cx++) {
            int low = 127, high = -128;
            for (int j = 0; j <= CHUNK; j += 4)
                for (int i = 0; i <= CHUNK; i += 4) {
                    const int h = heights[at(cx * CHUNK + i, cz * CHUNK + j)];
                    low = h < low ? h : low;
                    high = h > high ? h : high;
                }
            low_of[cz * 64 + cx] = low, high_of[cz * 64 + cx] = high;
        }
    for (int i = 0; i < 256; i++) shade[i] = tone(look.ground, i);
    haze = 0xFF000000 | look.haze;
    zenith = 0xFF000000 | look.sky;

    pvr_fog_table_color(1.0f, (look.haze >> 16 & 255) / 255.0f, (look.haze >> 8 & 255) / 255.0f,
                        (look.haze & 255) / 255.0f);
    pvr_fog_table_linear(FAR_Z * 0.45f, FAR_Z * 0.95f);
    pvr_poly_cxt_t cxt;
    pvr_poly_cxt_col(&cxt, PVR_LIST_OP_POLY);
    cxt.gen.culling = PVR_CULLING_NONE;
    pvr_poly_compile(&sky_hdr, &cxt);
    static uint16_t pixels[TEX * TEX] __attribute__((aligned(32)));
    make_detail(pixels, look.detail);
    terrain_free();
    heights = (const int8_t*)points;
    detail_texture = pvr_mem_malloc(sizeof(pixels));
    if (detail_texture) {
        pvr_txr_load(pixels, detail_texture, sizeof(pixels));
        pvr_poly_cxt_txr(&cxt, PVR_LIST_OP_POLY, PVR_TXRFMT_RGB565 | PVR_TXRFMT_NONTWIDDLED, TEX, TEX,
                         detail_texture, PVR_FILTER_BILINEAR);
    }
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.gen.fog_type = PVR_FOG_TABLE;
    pvr_poly_compile(&ground_hdr, &cxt);
    return true;
}

static void emit(float x, float y, float inv, uint32_t argb, bool end, float u = 0, float w = 0) {
    pvr_vertex_t* v = (pvr_vertex_t*)pvr_dr_target();  // straight into the store queues
    v->flags = end ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX;
    v->x = x;
    v->y = y;
    v->z = inv;
    v->u = u;
    v->v = w;
    v->argb = argb;
    v->oargb = 0;
    pvr_dr_commit(v);
}

static void project(const View& v, bool end) {
    const float inv = rcp(v.fwd);
    emit(320.0f + FOCAL * v.right * inv, 240.0f - FOCAL * v.up * inv, inv, v.argb, end, v.u, v.v);
}

// A triangle that may cross the near plane: cut it there, giving 3 or 4 corners.
static void clipped(const View& a, const View& b, const View& c) {
    const View* in[3] = {&a, &b, &c};
    View out[4];
    int n = 0;
    for (int i = 0; i < 3; i++) {
        const View& p = *in[i];
        const View& q = *in[(i + 1) % 3];
        if (p.fwd >= NEAR_Z) out[n++] = p;
        if ((p.fwd >= NEAR_Z) != (q.fwd >= NEAR_Z)) {
            float t = (NEAR_Z - p.fwd) / (q.fwd - p.fwd);
            out[n++] = {p.right + t * (q.right - p.right), p.up + t * (q.up - p.up), NEAR_Z, p.argb,
                        p.u + t * (q.u - p.u), p.v + t * (q.v - p.v)};
        }
    }
    if (n < 3) return;
    project(out[0], false);
    project(out[1], false);
    if (n == 4) {
        project(out[3], false);
        triangles++;
    }
    project(out[2], true);
    triangles++;
}

struct Scr {  // a vertex on the screen
    float x, y, inv;
};

static inline Scr screen(const View& v) {
    const float inv = rcp(v.fwd);
    return {320.0f + FOCAL * v.right * inv, 240.0f - FOCAL * v.up * inv, inv};
}

// A strip that alternates between two rows of points.
static void strip(const View* a, const View* b, int count) {
    static Scr sa[CHUNK + 1], sb[CHUNK + 1];
    bool front = true;
    for (int i = 0; i < count; i++)
        if (a[i].fwd < NEAR_Z || b[i].fwd < NEAR_Z) front = false;
    if (front) {
        for (int i = 0; i < count; i++) sa[i] = screen(a[i]), sb[i] = screen(b[i]);
        for (int i = 0; i < count; i++) {
            emit(sa[i].x, sa[i].y, sa[i].inv, a[i].argb, false, a[i].u, a[i].v);
            emit(sb[i].x, sb[i].y, sb[i].inv, b[i].argb, i == count - 1, b[i].u, b[i].v);
        }
        triangles += 2 * (count - 1);
    } else {
        for (int i = 0; i + 1 < count; i++) {
            clipped(a[i], b[i], a[i + 1]);
            clipped(a[i + 1], b[i], b[i + 1]);
        }
    }
}

static inline View to_view(float x, float y, float z, uint32_t argb) {
    if (light_count) argb = brighten(argb, light_at(x, y, z));
    const float u = x * (1 / TEX_METRES), v = z * (1 / TEX_METRES);
    mat_trans_single3_nodiv(x, y, z);  // by the camera matrix terrain_draw loaded
    return {x, y, z, argb, u, v};
}

static void chunk(int cx, int cz, int lod) {
    static View grid[CHUNK + 1][CHUNK + 1], skirt[CHUNK + 1];
    const int n = CHUNK / lod;
    // where the chunk starts in the field, and the field's own cells (no division in the loops)
    const int bx = wrapped(cx * CHUNK, period_x), bz = wrapped(cz * CHUNK, period_z);
    int col[CHUNK + 1], row[CHUNK + 1];
    for (int i = 0; i <= n; i++) {
        col[i] = bx + i * lod >= period_x ? bx + i * lod - period_x : bx + i * lod;
        row[i] = (bz + i * lod >= period_z ? bz + i * lod - period_z : bz + i * lod) * width;
    }
    for (int j = 0; j <= n; j++)
        for (int i = 0; i <= n; i++) {
            const int p = row[j] + col[i];
            grid[j][i] = to_view((cx * CHUNK + i * lod) * cell, heights[p] * height_step + lift,
                                 (cz * CHUNK + j * lod) * cell, shade[light[p]]);
        }
    for (int j = 0; j < n; j++) strip(grid[j], grid[j + 1], n + 1);

    // Skirts: each edge dropped a few metres, over the gap to a coarser neighbour.
    static View edge[CHUNK + 1];
    for (int side = 0; side < 4; side++) {
        for (int i = 0; i <= n; i++) {
            const int u = side < 2 ? i : (side == 2 ? 0 : n), v = side < 2 ? (side ? n : 0) : i;
            const int p = row[v] + col[u];
            edge[i] = grid[v][u];
            skirt[i] = to_view((cx * CHUNK + u * lod) * cell, heights[p] * height_step + lift - 6.0f * lod,
                               (cz * CHUNK + v * lod) * cell, shade[light[p]]);
        }
        strip(edge, skirt, n + 1);
    }
}

static void sky(void) {
    float horizon = 240.0f - FOCAL * cam_sp / cam_cp;
    const float inv = 1.0f / (FAR_Z * 2);
    horizon = fminf(fmaxf(horizon, 1.0f), 479.0f);
    pvr_prim(&sky_hdr, sizeof(sky_hdr));
    emit(0, horizon, inv, haze, false);
    emit(0, 0, inv, zenith, false);
    emit(640, horizon, inv, haze, false);
    emit(640, 0, inv, zenith, true);
    emit(0, 480, inv, haze, false);
    emit(0, horizon, inv, haze, false);
    emit(640, 480, inv, haze, false);
    emit(640, horizon, inv, haze, true);
}

unsigned terrain_draw(float x, float y, float z, float yaw, float pitch) {
    cam_x = x;
    cam_y = y;
    cam_z = z;
    cam_sy = sinf(yaw);
    cam_cy = cosf(yaw);
    cam_sp = sinf(pitch);
    cam_cp = cosf(pitch);
    triangles = 0;
    sky();
    pvr_prim(&ground_hdr, sizeof(ground_hdr));
    // world to camera for to_view (emit does not touch the matrix register, pvr_prim may)
    static matrix_t to_eye __attribute__((aligned(32)));
    const float basis[3][3] = {{-cam_cy, cam_sy * cam_sp, cam_sy * cam_cp},
                               {0, cam_cp, -cam_sp},
                               {cam_sy, cam_cy * cam_sp, cam_cy * cam_cp}};
    for (int c = 0; c < 3; c++) {
        for (int r = 0; r < 3; r++) to_eye[c][r] = basis[c][r];
        to_eye[c][3] = 0;
    }
    for (int r = 0; r < 3; r++) to_eye[3][r] = -(basis[0][r] * cam_x + basis[1][r] * cam_y + basis[2][r] * cam_z);
    to_eye[3][3] = 1;
    mat_load(&to_eye);
    const float half = CHUNK * cell * 0.5f;
    const int reach = (int)(FAR_Z / (2 * half)) + 1;
    const int column = (int)floorf(cam_x / (2 * half)), row = (int)floorf(cam_z / (2 * half));
    for (int cz = row - reach; cz <= row + reach; cz++)
        for (int cx = column - reach; cx <= column + reach; cx++) {
            // the chunk's height range, from the table made when the level loaded
            const int slot = wrapped(cz, chunks_z) * 64 + wrapped(cx, chunks_x);
            const int low = low_of[slot], high = high_of[slot];
            float x = (cx * 2 + 1) * half, z = (cz * 2 + 1) * half;
            float tall = (high - low) * height_step * 0.5f;
            float radius = sqrtf(2 * half * half + tall * tall);
            View c = to_view(x, low * height_step + lift + tall, z, 0);
            if (c.fwd + radius < NEAR_Z || c.fwd - radius > FAR_Z) continue;
            if (fabsf(c.right) - radius * 1.3f > c.fwd * (320.0f / FOCAL)) continue;
            if (fabsf(c.up) - radius * 1.3f > c.fwd * (240.0f / FOCAL)) continue;
            float dx = x - cam_x, dz = z - cam_z, d = sqrtf(dx * dx + dz * dz);
            chunk(cx, cz, d < 300 ? 1 : d < 650 ? 2 : d < 1100 ? 4 : 8);
        }
    return triangles;
}
