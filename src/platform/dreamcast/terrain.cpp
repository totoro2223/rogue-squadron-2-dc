// The ground of a level with relief: its height field in chunks of 16x16 cells,
// coarser with distance, with skirts to hide the seams between levels of detail.
// ponytail: one colour per level and baked light; the game's ground textures later.
#include "terrain.h"

#include <math.h>
#include <string.h>

#define CHUNK 16
#define NEAR_Z 4.0f
#define FAR_Z 1500.0f
#define FOCAL 440.0f

struct View {  // a vertex in camera space
    float right, up, fwd;
    uint32_t argb;
};

static int period_x, period_z, width;  // cells before it repeats; points in a row
static float cell, height_step, lift;
static const int8_t* heights;
static const uint8_t* light;
static uint32_t shade[256], haze, zenith;
static pvr_poly_hdr_t ground_hdr, sky_hdr;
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

void terrain_free(void) { heights = nullptr; }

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
    cxt.gen.fog_type = PVR_FOG_TABLE;
    pvr_poly_compile(&ground_hdr, &cxt);
    return true;
}

static void emit(float x, float y, float inv, uint32_t argb, bool end) {
    pvr_vertex_t v = {};
    v.flags = end ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX;
    v.x = x;
    v.y = y;
    v.z = inv;
    v.argb = argb;
    pvr_prim(&v, sizeof(v));
}

static void project(const View& v, bool end) {
    float inv = 1.0f / v.fwd;
    emit(320.0f + FOCAL * v.right * inv, 240.0f - FOCAL * v.up * inv, inv, v.argb, end);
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
            out[n++] = {p.right + t * (q.right - p.right), p.up + t * (q.up - p.up), NEAR_Z, p.argb};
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
    const float inv = 1.0f / v.fwd;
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
            emit(sa[i].x, sa[i].y, sa[i].inv, a[i].argb, false);
            emit(sb[i].x, sb[i].y, sb[i].inv, b[i].argb, i == count - 1);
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
    float dx = x - cam_x, dy = y - cam_y, dz = z - cam_z;
    float right = dz * cam_sy - dx * cam_cy, ahead = dx * cam_sy + dz * cam_cy;
    return {right, dy * cam_cp + ahead * cam_sp, ahead * cam_cp - dy * cam_sp, argb};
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
