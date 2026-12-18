// Red Two Dreamcast. Boots into the level selector: up and down pick, left and
// right jump a page, A or START goes. Flying: stick, A fires, X torpedo,
// triggers boost and brake, START pauses, Y back to the selector when paused or
// over. Hangar (before a mission, and its own entry): d-pad changes craft, A
// takes off (A again skips), B back.
// Left alone, the selector starts the first mission and it plays by itself.
// /cd/pick.txt (test discs): an entry number, or "tour" to go through them all.
#include <ctype.h>
#include <kos.h>
#include <malloc.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "game.h"
#include "music.h"
#include "ui.h"

#define DIR_PATH "/cd/ships"
#define TOUR_FRAMES 240

#define MENU_ROWS 15
#define IDLE_SECONDS 30
#define TOUR_SECONDS 7

struct Entry {
    const char* label;
    const char* path;  // nullptr: the first mission, at `phase`
    int phase;
};

// The level numbers are the disc's; the names are ours, from what each holds.
static const Entry entries[] = {
    {"ESTRELLA DE LA MUERTE: TORRES", nullptr, 0},
    {"ESTRELLA DE LA MUERTE: CAZAS", nullptr, 1},
    {"ESTRELLA DE LA MUERTE: TRINCHERA", nullptr, 2},
    {"00 TATOOINE", "/cd/lvl/l00_01.r2l", 0},
    {"02 ESCOMBROS 1", "/cd/lvl/l02_01.r2l", 0},
    {"02 ESCOMBROS 2", "/cd/lvl/l02_02.r2l", 0},
    {"03 HOTH", "/cd/lvl/l03_01.r2l", 0},
    {"04 PRISION DEL MAW 1", "/cd/lvl/l04_01.r2l", 0},
    {"04 PRISION DEL MAW 2", "/cd/lvl/l04_02.r2l", 0},
    {"05 ESPACIO", "/cd/lvl/l05_01.r2l", 0},
    {"06 KOTHLIS", "/cd/lvl/l06_01.r2l", 0},
    {"07 ACADEMIA IMPERIAL", "/cd/lvl/l07_01.r2l", 0},
    {"08 BESPIN 1", "/cd/lvl/l08_01.r2l", 0},
    {"08 BESPIN 2", "/cd/lvl/l08_02.r2l", 0},
    {"09 ENDOR 1", "/cd/lvl/l09_01.r2l", 0},
    {"09 ENDOR 2", "/cd/lvl/l09_02.r2l", 0},
    {"10 ESTRELLA DE LA MUERTE II", "/cd/lvl/l10_01.r2l", 0},
    {"10 NUCLEO", "/cd/lvl/l10_02.r2l", 0},
    {"11 ESPACIO", "/cd/lvl/l11_01.r2l", 0},
    {"12 DESTRUCTOR ESTELAR", "/cd/lvl/l12_01.r2l", 0},
    {"15 TRINCHERA", "/cd/lvl/l15_01.r2l", 0},
    {"16 DEFENSA IMPERIAL 1", "/cd/lvl/l16_01.r2l", 0},
    {"16 DEFENSA IMPERIAL 2", "/cd/lvl/l16_02.r2l", 0},
    {"17 YAVIN 4", "/cd/lvl/l17_01.r2l", 0},
    {"HANGAR DE YAVIN", "", 0},
};
#define ENTRIES (int)(sizeof(entries) / sizeof(entries[0]))

enum Mode { SPLASH, TITLE, MENU, OPTIONS, MISSION, SELECT };  // TITLE is the main menu

struct Vertex {  // as written by pack.py
    float x, y, z, u, v;
    uint32_t argb, end;
};

#define MAX_BATCHES 48  // textures
#define MAX_PARTS 256   // batches: the hangar's room comes cut in blocks

struct Batch {
    pvr_poly_hdr_t hdr;
    const Vertex* verts;  // inside Ship::file
    uint32_t count;
    float mid[3], radius;  // around its vertices, to skip what the camera cannot see
    uint32_t foil;         // 0 none, 1 or 2: the S-foil pair it is on
};

struct Ship {
    uint8_t* file;
    float radius;
    int batch_count, texture_count;
    Batch batches[MAX_PARTS];
    pvr_ptr_t textures[MAX_BATCHES];
};

static char names[48][32];
static int name_count;

static void list_ships(void) {
    file_t dir = fs_open(DIR_PATH, O_RDONLY | O_DIR);
    if (dir < 0) return;
    const dirent_t* entry;
    while (name_count < 48 && (entry = fs_readdir(dir)))
        if (strstr(entry->name, ".r2m") || strstr(entry->name, ".R2M"))
            snprintf(names[name_count++], sizeof(names[0]), "%s", entry->name);
    fs_close(dir);
}

static int craft[48], craft_count;  // the ship selector: the hangar models, else every model

static const char* craft_label(const char* file) {
    static const char* table[][2] = {{"xwing", "ALA-X"}, {"ywing", "ALA-Y"}, {"awing", "ALA-A"}, {"bwing", "ALA-B"},
        {"falcon", "HALCON MILENARIO"}, {"snowspeeder", "DESLIZADOR DE NIEVE"}, {"tie", "CAZA TIE"},
        {"vader", "TIE DE VADER"}, {"shuttle", "LANZADERA IMPERIAL"}, {"slave", "SLAVE I"}, {"nsf", "CAZA DE NABOO"},
        {"rudi", "COCHE DE NUBES"}, {"cloudcar", "COCHE DE NUBES"}};
    for (const auto& row : table)
        if (!strncmp(file, row[0], strlen(row[0])) && (file[strlen(row[0])] == '_' || file[strlen(row[0])] == '.')) return row[1];
    return file;
}

static void free_ship(Ship* ship) {
    pvr_wait_render_done();  // the last frame may still be reading the textures
    for (int i = 0; i < ship->texture_count; i++) pvr_mem_free(ship->textures[i]);
    free(ship->file);
    ship->file = nullptr;
    ship->texture_count = ship->batch_count = 0;
}

// Uploads the textures and builds one polygon header per batch. The sizes come
// from our own packer, but a damaged disc must not run off the buffer.
static bool parse_ship(Ship* ship, const uint8_t* p, const uint8_t* end) {
    struct { char magic[4]; uint32_t textures; float radius; uint32_t batches; } head;
    if (end - p < (int)sizeof(head)) return false;
    memcpy(&head, p, sizeof(head));
    p += sizeof(head);
    if (memcmp(head.magic, "R2M2", 4) || head.textures > MAX_BATCHES || head.batches > MAX_PARTS)
        return false;
    ship->radius = head.radius;

    uint16_t sizes[MAX_BATCHES][2];
    bool vq[MAX_BATCHES], mips[MAX_BATCHES], punch[MAX_BATCHES];  // 0x8000 in the width: VQ, a 2 KB codebook and a byte per 2x2 texels
    for (uint32_t i = 0; i < head.textures; i++) {
        if (end - p < 4) return false;
        memcpy(sizes[i], p, 4);
        p += 4;
        vq[i] = sizes[i][0] & 0x8000;
        mips[i] = sizes[i][0] & 0x4000;  // a byte per 2x2 texels of every level, then one for 1x1
        punch[i] = sizes[i][0] & 0x2000;  // ARGB1555: opaque here
        sizes[i][0] &= 0x1FFF;
        size_t bytes = sizes[i][0] * sizes[i][1] * 2;
        if (vq[i]) {
            bytes = 2048 + 1;
            for (int s = sizes[i][0]; s >= 2; s >>= 1) bytes += mips[i] ? s * s / 4 : 0;
            if (!mips[i]) bytes = 2048 + sizes[i][0] * sizes[i][1] / 4;
        }
        if (!bytes || bytes > (size_t)(end - p)) return false;
        pvr_ptr_t texture = pvr_mem_malloc(bytes);
        if (!texture) return false;
        if (vq[i]) pvr_txr_load(p, texture, bytes);
        else pvr_txr_load_ex(p, texture, sizes[i][0], sizes[i][1], PVR_TXRLOAD_16BPP);
        ship->textures[ship->texture_count++] = texture;
        p += bytes;
    }
    for (uint32_t i = 0; i < head.batches; i++) {
        struct { int32_t texture; uint32_t count; } batch;
        if (end - p < (int)sizeof(batch)) return false;
        memcpy(&batch, p, sizeof(batch));
        p += sizeof(batch);
        const uint32_t foil = batch.count >> 30;  // the top bits: the S-foil pair it is on
        batch.count &= 0x3FFFFFFF;
        if (batch.texture >= ship->texture_count || batch.count > (size_t)(end - p) / sizeof(Vertex))
            return false;

        pvr_poly_cxt_t cxt;
        if (batch.texture < 0)
            pvr_poly_cxt_col(&cxt, PVR_LIST_OP_POLY);
        else
            pvr_poly_cxt_txr(&cxt, PVR_LIST_OP_POLY, (punch[batch.texture] ? PVR_TXRFMT_ARGB1555 : PVR_TXRFMT_RGB565) | PVR_TXRFMT_TWIDDLED | (vq[batch.texture] ? PVR_TXRFMT_VQ_ENABLE : 0),
                             sizes[batch.texture][0], sizes[batch.texture][1],
                             ship->textures[batch.texture], PVR_FILTER_BILINEAR);
        if (batch.texture >= 0 && mips[batch.texture]) cxt.txr.mipmap = PVR_MIPMAP_ENABLE;
        cxt.gen.culling = PVR_CULLING_NONE;
        cxt.gen.specular = PVR_SPECULAR_ENABLE;  // game.cpp lights these too (Y-wing, wreckage)
        Batch& out = ship->batches[ship->batch_count++];
        pvr_poly_compile(&out.hdr, &cxt);
        out.verts = (const Vertex*)p;
        out.count = batch.count;
        out.foil = foil;
        float low[3] = {1e9f, 1e9f, 1e9f}, high[3] = {-1e9f, -1e9f, -1e9f};
        for (uint32_t n = 0; n < batch.count; n++) {
            const float at[3] = {out.verts[n].x, out.verts[n].y, out.verts[n].z};
            for (int k = 0; k < 3; k++) low[k] = fminf(low[k], at[k]), high[k] = fmaxf(high[k], at[k]);
        }
        float square = 0;
        for (int k = 0; k < 3; k++) out.mid[k] = (low[k] + high[k]) / 2, square += (high[k] - out.mid[k]) * (high[k] - out.mid[k]);
        out.radius = sqrtf(square);
        p += batch.count * sizeof(Vertex);
    }
    return true;
}

static bool load_ship(const char* name, Ship* ship) {
    char path[64];
    snprintf(path, sizeof(path), name[0] == '/' ? "%s" : DIR_PATH "/%s", name);
    free_ship(ship);
    file_t f = fs_open(path, O_RDONLY);
    if (f < 0) return false;
    size_t size = fs_total(f);
    ship->file = size < 4 * 1024 * 1024 ? (uint8_t*)memalign(32, size) : nullptr;
    bool ok = ship->file && fs_read(f, ship->file, size) == (ssize_t)size;
    fs_close(f);
    ok = ok && parse_ship(ship, ship->file, ship->file + size);
    if (!ok) free_ship(ship);
    return ok;
}

static void draw(const Ship* ship, float yaw, float pitch, float dist, float mid_x = 320, float mid_y = 240, float zbase = 0) {
    const float cy = cosf(yaw), sy = sinf(yaw), cp = cosf(pitch), sp = sinf(pitch);
    const float focal = 480.0f;
    pvr_vertex_t v = {};
    for (int b = 0; b < ship->batch_count; b++) {
        const Batch& batch = ship->batches[b];
        pvr_prim(&batch.hdr, sizeof(batch.hdr));
        for (uint32_t i = 0; i < batch.count; i++) {
            const Vertex& s = batch.verts[i];
            float x = s.x * cy + s.z * sy, z = s.z * cy - s.x * sy;
            float y = s.y * cp - z * sp;
            z = s.y * sp + z * cp;
            // dist stays above the radius, so nothing reaches the camera: no clipping.
            float inv = 1.0f / (dist - z);
            v.flags = s.end ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX;
            v.x = mid_x + focal * x * inv;
            v.y = mid_y - focal * y * inv;
            v.z = zbase ? zbase + inv * dist * 2 : inv;  // zbase: in front of the 2D backdrop (its depth is 10 and up)
            v.u = s.u;
            v.v = s.v;
            v.argb = s.argb;
            pvr_prim(&v, sizeof(v));
        }
    }
}

// A model seen from a camera anywhere in the room: its place (x, y, z, turn, scale) and the camera's
// (x, y, z, turn, pitch down). Triangles are cut at the near plane, the camera is inside the room.
struct Pt {
    float x, y, z, u, v;
    uint32_t argb;
};

#include "sh4.h"

static float mirror = 1;  // -1: +x of the camera is to the left of the screen

static inline void put(const Pt& p, bool last, float mid_x, float mid_y, float zbase) {
    const float inv = rcp(p.z);
    pvr_vertex_t* v = (pvr_vertex_t*)pvr_dr_target();  // straight into the store queues
    v->flags = last ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX;
    v->x = mid_x + mirror * 480.0f * p.x * inv;
    v->y = mid_y - 480.0f * p.y * inv;
    v->z = zbase + inv * 8.0f;
    v->u = p.u;
    v->v = p.v;
    v->argb = p.argb;
    v->oargb = 0;
    pvr_dr_commit(v);
}

static void triangle(const Pt& a, const Pt& b, const Pt& c, float mid_x, float mid_y, float zbase) {
    const float near_z = 0.08f;
    const Pt in[3] = {a, b, c};
    Pt out[4];
    int n = 0;
    for (int i = 0; i < 3; i++) {
        const Pt &p = in[i], &q = in[(i + 1) % 3];
        if (p.z >= near_z) out[n++] = p;
        if ((p.z >= near_z) != (q.z >= near_z)) {
            const float t = (near_z - p.z) / (q.z - p.z);
            out[n++] = {p.x + (q.x - p.x) * t, p.y + (q.y - p.y) * t, near_z, p.u + (q.u - p.u) * t, p.v + (q.v - p.v) * t, p.argb};
        }
    }
    if (n < 3) return;
    static const int order[2][4] = {{0, 1, 2, 2}, {0, 1, 3, 2}};
    for (int i = 0; i < n; i++) put(out[order[n - 3][i]], i == n - 1, mid_x, mid_y, zbase);
}

// A piece of a strip, in camera space: whole when it is all ahead (a third of the vertices), else cut triangle by
// triangle; nothing when it is all to one side of a centred screen.
static void piece(const Pt* p, int n, float mid_x, float mid_y, float zbase) {
    bool ahead = true;
    unsigned out = mid_x == 320 ? 15 : 0;  // the sides every vertex is beyond
    for (int i = 0; i < n; i++) {
        if (p[i].z < 0.08f) ahead = false;
        const float wx = p[i].z * 0.68f, wy = p[i].z * 0.52f;
        out &= (p[i].x > wx) | (-p[i].x > wx) << 1 | (p[i].y > wy) << 2 | (-p[i].y > wy) << 3;
    }
    if (out) return;
    if (ahead)
        for (int i = 0; i < n; i++) put(p[i], i == n - 1, mid_x, mid_y, zbase);
    else
        for (int i = 2; i < n; i++) triangle(p[i - 2], p[i - 1], p[i], mid_x, mid_y, zbase);
}

// The model's axes with an S-foil pair rolled open (they are stored closed), about the fuselage.
static __attribute__((noinline)) void turned(float out[4][4], const float in[4][4], uint32_t foil, float shut) {
    const float turn = foil ? (1 - shut) * FOIL_ANGLE : 0;
    const float s = sinf(foil == 2 ? -turn : turn), c = cosf(turn);
    for (int i = 0; i < 4; i++) {
        out[0][i] = in[0][i] * c + in[1][i] * s;
        out[1][i] = in[1][i] * c - in[0][i] * s;
        out[2][i] = in[2][i];
        out[3][i] = in[3][i];
    }
}

static void draw_free(const Ship* ship, const float m[5], const float c[5], float mid_x, float mid_y, float zbase,
                      float shut = 1) {
    const float my = sinf(m[3]), mc = cosf(m[3]), cy = cosf(c[3]), sy = sinf(c[3]), cp = cosf(c[4]), sp = sinf(c[4]);
    const float k = m[4], dx = m[0] - c[0], dy = m[1] - c[1], dz = m[2] - c[2];
    // model to camera in one matrix, for the SH4's vector unit: x right, y up, z ahead
    const float xx = (mc * cy + my * sy) * k, xz = (my * cy - mc * sy) * k, xt = dx * cy - dz * sy;
    const float zx = (mc * sy - my * cy) * k, zz = (my * sy + mc * cy) * k, zt = dx * sy + dz * cy;
    static matrix_t to_eye __attribute__((aligned(32)));
    const float columns[4][4] = {{xx, zx * sp, zx * cp, 0}, {0, k * cp, -k * sp, 0}, {xz, zz * sp, zz * cp, 0},
                                 {xt, dy * cp + zt * sp, zt * cp - dy * sp, 1}};
    memcpy(to_eye, columns, sizeof(columns));
    static Pt w[64];
    for (int b = 0; b < ship->batch_count; b++) {
        const Batch& batch = ship->batches[b];
        float axes[4][4];
        turned(axes, columns, batch.foil, shut);
        for (int i = 0; i < 4; i++)
            for (int j = 0; j < 4; j++) to_eye[i][j] = axes[i][j];
        mat_load(&to_eye);
        float ax = batch.mid[0], ay = batch.mid[1], az = batch.mid[2];
        mat_trans_single3_nodiv(ax, ay, az);
        const float r = batch.radius * k;
        if (az + r < 0.08f) continue;  // behind
        if (mid_x == 320 && (fabsf(ax) - r * 1.3f > az * 0.68f || fabsf(ay) - r * 1.3f > az * 0.52f)) continue;  // to a side
        uint32_t* header = (uint32_t*)pvr_dr_target();
        memcpy(header, &batch.hdr, 32);
        pvr_dr_commit(header);
        if (az - r > 0.08f) {  // all of it ahead: the assembly loop, straight to screen
            static matrix_t screen __attribute__((aligned(32)));
            sh4_screen_matrix(&screen, axes[0], axes[1], axes[2], axes[3], mirror * 480, 480, mid_x, mid_y);
            mat_load(&screen);
            sh4_strips(batch.verts, batch.count, 8, zbase);
            continue;
        }
        int have = 0;
        for (uint32_t i = 0; i < batch.count; i++) {
            const Vertex& s = batch.verts[i];
            float x = s.x, y = s.y, z = s.z;
            mat_trans_single3_nodiv(x, y, z);
            w[have++] = {x, y, z, s.u, s.v, s.argb};
            if (s.end || have == 64) {
                if (have >= 3) piece(w, have, mid_x, mid_y, zbase);
                if (s.end) have = 0;
                else w[0] = w[62], w[1] = w[63], have = 2;  // the strip goes on
                mat_load(&to_eye);
            }
        }
    }
}

// The craft selector: the game's own hangar at Yavin (hangar.py, level 20 of the disc). Ten craft stand where
// the level parks them; five can be chosen, each with the take-off scene of the game, whose first frame is
// the view the selector has of it. ponytail: the flight from one view to the next is ours (a straight ease).
#define HANGAR "/cd/hangar/"
#define SCENE_FRAMES 181

struct Parked {
    uint32_t model;  // 0 X-wing, 1 Y-wing
    float x, y, z, yaw;
};
struct Choice {
    uint32_t parked;
    float frame[SCENE_FRAMES][9];  // craft x y z heading, camera x y z pitch yaw
};
static Parked parked[16];
static Choice choices[5];
static uint32_t parked_count, choice_count;
static Ship hall, craft_near[2], craft_mid[2], craft_far[2], flown;
static int choice;
static float mine_shut = 1;  // the S-foils of the craft being looked at: they open once the camera is there
static float eye[5], eye_from[5], travel;  // camera x y z yaw pitch; how far the flight to the next view is
static float takeoff = -1;                 // frame of the take-off scene, or -1
static float hangar_dt;                    // seconds the last frame took: the scenes run at 30 a second
static bool hangar_up;

static void hangar_free(void) {
    free_ship(&hall);
    for (int i = 0; i < 2; i++) free_ship(&craft_near[i]), free_ship(&craft_mid[i]), free_ship(&craft_far[i]);
    hangar_up = false;
}

// The camera of a moment of a scene, as draw_free takes it.
static void eye_of(const float* f, float out[5]) {
    out[0] = f[4], out[1] = f[5], out[2] = f[6];
    out[3] = f[8] + F_PI;
    out[4] = -f[7];
}

static bool hangar_load(void) {
    bool ok = false;
    file_t f = fs_open(HANGAR "hangar.bin", O_RDONLY);
    if (f >= 0) {
        ok = fs_read(f, &parked_count, 4) == 4 && parked_count <= 16
            && fs_read(f, parked, parked_count * sizeof(Parked)) == (ssize_t)(parked_count * sizeof(Parked))
            && fs_read(f, &choice_count, 4) == 4 && choice_count && choice_count <= 5
            && fs_read(f, choices, choice_count * sizeof(Choice)) == (ssize_t)(choice_count * sizeof(Choice));
        fs_close(f);
    }
    ok = ok && load_ship(HANGAR "room.r2m", &hall);
    static const char* const file[2][3] = {{HANGAR "xwing.r2m", HANGAR "xwing_far.r2m", HANGAR "xwing_mid.r2m"},
                                           {HANGAR "ywing.r2m", HANGAR "ywing_far.r2m", HANGAR "ywing_mid.r2m"}};
    for (int i = 0; i < 2 && ok; i++) {
        ok = load_ship(file[i][0], &craft_near[i]) && load_ship(file[i][1], &craft_far[i])
             && load_ship(file[i][2], &craft_mid[i]);
    }
    printf("red_two_dc: hangar %s, %u KB video memory free\n", ok ? "loaded" : "FAILED",
           (unsigned)(pvr_mem_available() / 1024));
    if (!ok) return false;
    choice %= (int)choice_count;
    eye_of(choices[choice].frame[0], eye);
    travel = 1;
    takeoff = -1;
    return hangar_up = true;
}

static void hangar_turn(int by) {
    memcpy(eye_from, eye, sizeof(eye));
    choice = (choice + by + (int)choice_count) % (int)choice_count;
    travel = 0;
}

static bool in_view(const float at[3], float radius) {
    const float x = at[0] - eye[0], y = at[1] - eye[1], z = at[2] - eye[2];
    const float cy = cosf(eye[3]), sy = sinf(eye[3]), cp = cosf(eye[4]), sp = sinf(eye[4]);
    const float x1 = x * cy - z * sy, z1 = x * sy + z * cy, y2 = y * cp + z1 * sp, z2 = z1 * cp - y * sp;
    return z2 + radius > 0 && fabsf(x1) - radius * 1.3f < z2 * 0.67f && fabsf(y2) - radius * 1.3f < z2 * 0.5f;
}

static void hangar_draw(void) {
    float craft_now[4] = {};
    const Choice& c = choices[choice];
    if (takeoff >= 0) {
        const int a = (int)takeoff, b = a + 1 < SCENE_FRAMES ? a + 1 : a;
        const float k = takeoff - a;
        float f[9];
        for (int i = 0; i < 9; i++) f[i] = c.frame[a][i] + (i == 3 || i == 8 ? 0 : (c.frame[b][i] - c.frame[a][i]) * k);
        memcpy(craft_now, f, sizeof(craft_now));
        eye_of(f, eye);
    } else if (travel < 1) {
        travel = fminf(travel + hangar_dt / 1.2f, 1.0f);
        float to[5];
        eye_of(c.frame[0], to);
        const float s = travel * travel * (3 - 2 * travel);
        for (int i = 0; i < 5; i++) {
            float d = to[i] - eye_from[i];
            if (i == 3) d = atan2f(sinf(d), cosf(d));  // the short way round
            eye[i] = eye_from[i] + d * s;
        }
    }
    // parked craft keep their wings closed; the chosen one shows them off and closes them again to leave
    const float shut = takeoff >= 0 || travel < 1 ? 1 : 0, step = hangar_dt / FOIL_SECONDS;
    mine_shut = shut > mine_shut ? fminf(mine_shut + step, shut) : fmaxf(mine_shut - step, shut);
    pvr_list_begin(PVR_LIST_OP_POLY);
    ui_begin(false);
    ui_box(0, 0, 640, 480, 0xFF000000);
    mirror = -1;  // the level is right handed, like the missions
    const float origin[5] = {0, 0, 0, 0, 1};
    draw_free(&hall, origin, eye, 320, 240, 12);
    int close = 2;  // parked craft that may take the middle mesh: the vertex buffer holds no more
    for (uint32_t i = 0; i < parked_count; i++) {
        const Parked& p = parked[i];
        float m[5] = {p.x, p.y, p.z, p.yaw, 1};
        const bool mine = i == c.parked;
        if (mine && takeoff >= 0) memcpy(m, craft_now, sizeof(craft_now));
        const Ship* s = mine ? &craft_near[p.model & 1] : &craft_far[p.model & 1];
        if (!in_view(m, s->radius)) continue;
        const float x = m[0] - eye[0], y = m[1] - eye[1], z = m[2] - eye[2];
        if (!mine && close > 0 && x * x + y * y + z * z < 36 * s->radius * s->radius)  // over some 160 pixels
            s = &craft_mid[p.model & 1], close--;
        draw_free(s, m, eye, 320, 240, 12, mine ? mine_shut : 1);
    }
    mirror = 1;
    pvr_list_finish();
}

// A field of stars behind the menus, drifting past.
static void draw_stars(unsigned frame) {
    uint32_t seed = 777;
    for (int i = 0; i < 90; i++) {
        seed = seed * 1103515245 + 12345;
        const float speed = 0.3f + (seed >> 24) % 5 * 0.25f;
        seed = seed * 1103515245 + 12345;
        const float x = fmodf((seed >> 8) % 640 + 640 - frame * speed, 640.0f), y = (seed >> 20) % 480;
        const uint32_t grey = 0x60 + (uint32_t)(speed * 150);
        ui_box(x, y, x + 1 + speed, y + 1, 0xFF000000 | grey << 16 | grey << 8 | grey);
    }
}

// The game's title picture, while the title and the options are up; stars elsewhere.
static int scene_seen = -1;
static unsigned scene_start;
static bool title_art, title_tried, symbol_tried, room_tried;
static Ship symbol;  // the Rebel symbol of the game's menus, turning behind them
static Ship room_table, room_center;  // the briefing room of the mission selector
static float sym_x = 500, sym_y = 250;

static void drop_art(void) {
    ui_title_free();
    title_art = title_tried = false;
    free_ship(&symbol);
    symbol_tried = false;
}

static void drop_title(void) {
    drop_art();
    free_ship(&room_table);
    free_ship(&room_center);
    room_tried = false;
    scene_seen = -1;
}

// How the screens open, from the game's own animations (anim.txt): "name|first frame|value per frame".
struct Curve {
    char name[12];
    int first, count;
    float v[64];
};
static Curve curves[16];
static int curve_count;

static void load_anim(void) {
    file_t f = fs_open("/cd/anim.txt", O_RDONLY);
    if (f < 0) return;
    static char buffer[8192];
    const ssize_t size = fs_read(f, buffer, sizeof(buffer) - 1);
    fs_close(f);
    if (size <= 0) return;
    buffer[size] = 0;
    for (char* line = strtok(buffer, "\n"); line && curve_count < 16; line = strtok(nullptr, "\n")) {
        char* first = strchr(line, '|');
        char* values = first ? strchr(first + 1, '|') : nullptr;
        if (!values) continue;
        *first = *values = 0;
        Curve& c = curves[curve_count++];
        snprintf(c.name, sizeof(c.name), "%s", line);
        c.first = atoi(first + 1);
        for (char* tok = strtok(values + 1, " "); tok && c.count < 64; tok = strtok(nullptr, " ")) c.v[c.count++] = atof(tok);
    }
}

// The value of a curve at a time in frames (30 a second), held at both ends.
static bool curve_at(const char* name, float t, float* out) {
    for (int i = 0; i < curve_count; i++) {
        const Curve& c = curves[i];
        if (strcmp(c.name, name) || !c.count) continue;
        float k = fminf(fmaxf(t - c.first, 0.0f), (float)(c.count - 1));
        const int a = (int)k, b = a + 1 < c.count ? a + 1 : a;
        *out = c.v[a] + (c.v[b] - c.v[a]) * (k - a);
        return true;
    }
    return false;
}

// What each screen looks at: a camera that eases to its place, so a change of screen is a flight.
enum Scene { S_SYMBOL, S_OPTIONS, S_ROOM };
struct Cam {
    float dist, pitch, yaw, x, y;
};
static Cam cam = {6, 0.25f, 0, 500, 250};

static float fade;      // black over the screen, 0..1
static int fade_dir;    // +1 going out, -1 coming in

static void fade_quad(void) {
    if (fade > 0.01f) ui_box(0, 0, 640, 480, (uint32_t)(fminf(fade, 1.0f) * 255) << 24);
}

static void ease(float* v, float to, float k) {
    *v += (to - *v) * k;
}

// What a screen needs from the disc, before its frame starts (a loading screen shows meanwhile).
static void preload(bool picture, Scene scene) {
    if (picture && !title_tried) {
        title_art = ui_title_load(), title_tried = true;
    } else if (!picture && scene != S_ROOM && !symbol_tried) {
        load_ship("rebelSymbol.r2m", &symbol), symbol_tried = true;
    } else if (!picture && scene == S_ROOM && !room_tried) {
        load_ship("rbrTable.r2m", &room_table);
        load_ship("rbrCenter.r2m", &room_center), room_tried = true;
    }
}

static void backdrop(unsigned frame, bool picture, Scene scene = S_SYMBOL) {
    if ((int)scene != scene_seen) {  // arriving: the screen's own animation starts now
        scene_seen = scene;
        scene_start = frame;
        cam.dist = 3.4f * 2.2f;
        cam.pitch = 0.75f;
    }
    const float t = (frame - scene_start) * 0.5f;  // frames of the game's animations
    // the symbol's camera: distance in radii, pitch, turn, and where on the screen it sits
    const float to_dist = scene == S_OPTIONS ? 4.6f : 3.4f;
    const float to_pitch = scene == S_OPTIONS ? 0.55f : 0.25f + 0.1f * sinf(frame * 0.013f);
    float to_y = scene == S_OPTIONS ? sym_y + 40 : sym_y;
    float v;
    if (scene == S_OPTIONS && curve_at("opt.9", t, &v)) to_y = 240 - v + 40;  // it falls in with the items
    ease(&cam.dist, to_dist, 0.045f);
    ease(&cam.pitch, to_pitch, 0.045f);
    ease(&cam.x, scene == S_OPTIONS ? sym_x - 60 : sym_x, 0.06f);
    cam.y = scene == S_OPTIONS && curve_at("opt.9", t, &v) ? to_y : cam.y + (to_y - cam.y) * 0.06f;
    cam.yaw += scene == S_OPTIONS ? 0.03f : 0.02f;
    pvr_list_begin(PVR_LIST_OP_POLY);
    ui_begin(false);
    if (picture && title_art) {
        ui_title_draw();
    } else {
        ui_box(0, 0, 640, 480, 0xFF050810);
        ui_box(0, 300, 640, 480, 0xFF0A1424);
        if (scene != S_ROOM) draw_stars(frame);
        if (scene == S_ROOM) {
            // the briefing room's camera: flies in to its place in 48 frames, then stays
            float p[3] = {0, 1.56f, -4.28f};
            const char* axis[3] = {"cam.1", "cam.2", "cam.3"};
            for (int i = 0; i < 3; i++) curve_at(axis[i], t + 1, &p[i]);
            const float focus_y = 0.3f, h = sqrtf(p[0] * p[0] + p[2] * p[2]);
            const float camera[5] = {p[0], p[1], p[2], atan2f(-p[0], -p[2]), atan2f(p[1] - focus_y, h)};
            const float spin = frame * 0.00125f;  // the game turns the table once in 2520 frames
            const float table[5] = {0, 0, 0, spin, 1}, hall[5] = {0, 0, 0, 0, 1};
            if (room_center.file) draw_free(&room_center, hall, camera, 470, 250, 12);
            if (room_table.file) draw_free(&room_table, table, camera, 470, 250, 12);
        } else if (symbol.file) {
            draw(&symbol, cam.yaw, cam.pitch, symbol.radius * cam.dist, cam.x, cam.y, 12);
        }
    }
    pvr_list_finish();
}

static void title_text(void) {
    const char* title = "ROGUE SQUADRON II";
    ui_game_text(320 - ui_game_width(1.4f, title) / 2, 50, 0xFFFFD040, 1.4f, "%s", title);
    const char* sub = "RED TWO - PORT PARA DREAMCAST";
    ui_game_text(320 - ui_game_width(0.7f, sub) / 2, 100, 0xFF80B0D0, 0.7f, "%s", sub);
}

// The game's own words and the places its screens give them: /cd/menu.txt, "key|text" and "@name|x|y".
struct MenuLine {
    char key[44], text[80];
    float x, y;
};
static MenuLine mlines[300];
static int mcount;

static void load_menu(const char* path) {
    file_t f = fs_open(path, O_RDONLY);
    if (f < 0) return;
    static char buffer[24 * 1024];
    const ssize_t size = fs_read(f, buffer, sizeof(buffer) - 1);
    fs_close(f);
    if (size <= 0) return;
    buffer[size] = 0;
    for (char* line = strtok(buffer, "\n"); line && mcount < 300; line = strtok(nullptr, "\n")) {
        char* bar = strchr(line, '|');
        if (!bar) continue;
        *bar = 0;
        MenuLine& m = mlines[mcount++];
        snprintf(m.key, sizeof(m.key), "%s", line);
        if (line[0] == '@') {
            m.x = atof(bar + 1);
            char* second = strchr(bar + 1, '|');
            m.y = second ? atof(second + 1) : 0;
        } else {
            snprintf(m.text, sizeof(m.text), "%s", bar + 1);
        }
    }
}

static const char* mtext(const char* key, const char* fallback) {
    for (int i = 0; i < mcount; i++)
        if (mlines[i].key[0] != '@' && !strcmp(mlines[i].key, key) && mlines[i].text[0]) return mlines[i].text;
    return fallback;
}

// Where a screen puts something, in screen pixels: the scene's units are about pixels, y up from the middle.
static void mpos(const char* name, float* x, float* y, float fx, float fy) {
    *x = fx;
    *y = fy;
    for (int i = 0; i < mcount; i++)
        if (mlines[i].key[0] == '@' && !strcmp(mlines[i].key + 1, name)) {
            *x = 320 + mlines[i].x;
            *y = 240 - mlines[i].y;
        }
}

// One row of a menu: a sprite from the game, or text, with the chosen row lit.
static void row(float x, float y, bool chosen, Sprite art, const char* text) {
    float w = ui_game_width(0.9f, text), h = 32;
    if (art != SP_COUNT && ui_have_art()) ui_sprite_size(art, &w, &h);
    ui_box(x - 12, y - 2, x + w + 14, y + 34, chosen ? 0xB0C08010 : 0x90000000);
    const uint32_t color = chosen ? 0xFFFFFFFF : 0xFFC0C8D0;
    if (art != SP_COUNT && ui_have_art()) ui_sprite(art, x, y, w, h, color);
    else ui_game_text(x, y + 4, color, 0.9f, "%s", text);
}

// The game's title picture with START and OPTIONS where its screen puts them.
static void draw_splash(int selected, unsigned frame) {
    preload(true, S_SYMBOL);
    pvr_wait_ready();
    pvr_scene_begin();
    backdrop(frame, true);
    pvr_list_begin(PVR_LIST_TR_POLY);
    ui_begin(true);
    if (!title_art) title_text();
    const Sprite art[2] = {SP_START, SP_OPTIONS};
    const char* key[2] = {"title.start", "title.options"};
    for (int i = 0; i < 2; i++) {
        float x, y, w = 128, h = 32;
        mpos(key[i], &x, &y, 150, 50 + 34 * i);
        if (ui_have_art()) ui_sprite_size(art[i], &w, &h);
        const uint32_t pulse = i == selected ? 0xC0 + (uint32_t)(0x3F * (0.5f + 0.5f * sinf(frame * 0.1f))) : 0x90;
        if (ui_have_art()) {
            ui_box(x - 10, y - h / 2 - 3, x + w + 10, y + h / 2 + 3, i == selected ? 0xB0C08010 : 0x70000000);
            ui_sprite(art[i], x, y - h / 2, w, h, 0xFF000000 | pulse << 16 | pulse << 8 | pulse);
        } else {
            ui_game_text(x, y - 12, 0xFFFFFFFF, 1.0f, i ? "OPCIONES" : "START");
        }
    }
    fade_quad();
    pvr_list_finish();
    pvr_scene_finish();
}

static void draw_main(int selected, unsigned frame) {
    preload(false, S_SYMBOL);
    pvr_wait_ready();
    pvr_scene_begin();
    backdrop(frame, false, S_SYMBOL);
    pvr_list_begin(PVR_LIST_TR_POLY);
    ui_begin(true);
    title_text();
    const float x = 50, y = 170;
    row(x, y, selected == 0, SP_COUNT, "JUGAR");
    row(x, y + 44, selected == 1, SP_COUNT, mtext("rbr/SelMission", "SELECTOR DE NIVELES"));
    row(x, y + 88, selected == 2, SP_COUNT, "HANGAR");
    ui_game_text(50, y + 150, 0xFFC0C8D0, 0.6f, "B: VOLVER AL TITULO");
    fade_quad();
    pvr_list_finish();
    pvr_scene_finish();
}

static const char* const OPTION_ITEMS[7] = {"rogueLeaders", "passcodes", "gameSettings", "videoSettings",
                                            "soundSettings", "specialFeatures", "back"};
static uint64_t notice_until;

// The options screen of the game: its title and its seven entries where its scene places them.
static void draw_options(int selected, unsigned frame) {
    preload(false, S_OPTIONS);
    pvr_wait_ready();
    pvr_scene_begin();
    backdrop(frame, false, S_OPTIONS);
    pvr_list_begin(PVR_LIST_TR_POLY);
    ui_begin(true);
    float x, y;
    const float t = (frame - scene_start) * 0.5f;
    float v;
    mpos("opt.title", &x, &y, 130, 80);
    if (curve_at("opt.1", t, &v)) y = 240 - v;
    ui_game_text(x - 21, y - 14, 0xFFFFD040, 1.1f, "%s", mtext("opts/main/options", "OPCIONES"));
    for (int i = 0; i < 7; i++) {
        char key[48], at[24];
        snprintf(key, sizeof(key), "opts/main/%s", OPTION_ITEMS[i]);
        snprintf(at, sizeof(at), "opt.%s", OPTION_ITEMS[i]);
        mpos(at, &x, &y, 130, 130 + 30 * i);
        char track[12];
        snprintf(track, sizeof(track), "opt.%d", i + 2);
        if (curve_at(track, t, &v)) y = 240 - v;  // the game's own fall into place
        const char* text = mtext(key, OPTION_ITEMS[i]);
        const float w = ui_game_width(0.8f, text);
        ui_box(x - 30, y - 15, x - 21 + w + 12, y + 13, i == selected ? 0xB0C08010 : 0x90000000);
        ui_game_text(x - 21, y - 12, i == selected ? 0xFFFFFFFF : 0xFFC8D0D8, 0.8f, "%s", text);
        if (i == 2) ui_game_text(x - 21 + w + 24, y - 10, 0xFFFFD040, 0.7f, "DEBUG: %s", game_debug() ? "SI" : "NO");
    }
    if (timer_ms_gettime64() < notice_until)
        ui_game_text(50, 440, 0xFFFF9060, 0.8f, "NO DISPONIBLE EN ESTE PORT");
    fade_quad();
    pvr_list_finish();
    pvr_scene_finish();
}

static void draw_menu(int selected, unsigned frame) {
    preload(false, S_ROOM);
    pvr_wait_ready();
    pvr_scene_begin();
    backdrop(frame, false, S_ROOM);
    pvr_list_begin(PVR_LIST_TR_POLY);
    ui_begin(true);
    ui_box(40, 8, 410, 472, 0x90050810);  // the room shows on the right
    ui_game_text(64, 16, 0xFFFFE070, 1.0f, "%s", mtext("rbr/SelMission", "SELECTOR DE NIVELES"));
    ui_game_text(64, 44, 0xFF8090A0, 0.6f, "A: JUGAR   B: ATRAS   IZQ/DER: SALTAR");
    int first = selected - MENU_ROWS / 2;
    if (first > ENTRIES - MENU_ROWS) first = ENTRIES - MENU_ROWS;
    if (first < 0) first = 0;
    for (int i = first; i < first + MENU_ROWS && i < ENTRIES; i++) {
        const float y = 76 + 25 * (i - first);
        if (i == selected) ui_box(54, y - 1, 400, y + 23, 0x602050A0);
        char label[64];
        snprintf(label, sizeof(label), "%s", entries[i].label);
        if (isdigit((unsigned char)label[0]) && isdigit((unsigned char)label[1])) {
            char key[16];
            snprintf(key, sizeof(key), "rbr/lvl/l%.2s", label);
            const size_t n = strlen(entries[i].label);
            const char* name = mtext(key, nullptr);
            if (name) {
                const bool part = n > 3 && entries[i].label[n - 2] == ' ' && isdigit((unsigned char)entries[i].label[n - 1]);
                snprintf(label, sizeof(label), "%.2s %s%s%.1s", entries[i].label, name, part ? " " : "", part ? entries[i].label + n - 1 : "");
            }
        }
        ui_game_text(64, y + 2, i == selected ? 0xFFFFFFFF : 0xFFA0B0C0, 0.62f, "%s", label);
    }
    fade_quad();
    pvr_list_finish();
    pvr_scene_finish();
}

// -1: no test pick; ENTRIES: go through them all.
static int read_pick(void) {
    char text[8] = {};
    file_t f = fs_open("/cd/pick.txt", O_RDONLY);
    if (f < 0) return -1;
    fs_read(f, text, sizeof(text) - 1);
    fs_close(f);
    if (!strncmp(text, "tour", 4)) return ENTRIES;
    if (!strncmp(text, "main", 4)) return -2;  // test discs: the main menu
    if (!strncmp(text, "opts", 4)) return -3;  // and the options
    if (!strncmp(text, "menu", 4)) return -4;  // and the mission selector
    const int n = atoi(text);
    return n >= 0 && n < ENTRIES ? n : -1;
}

int main(void) {
    pvr_init_params_t params = {};
    params.opb_sizes[0] = PVR_BINSIZE_32;  // opaque polygons
    params.opb_sizes[2] = PVR_BINSIZE_16;  // translucent: the mission's HUD
    params.opb_sizes[4] = PVR_BINSIZE_16;  // punch-through: see-through textures
    params.vertex_buf_size = 1792 * 1024;  // two of them come out of video memory: 2048 left l15's textures out
    params.opb_overflow_count = 8;
    pvr_init(&params);
    ui_init();
    music_init();
    static Ship pieces[DEBRIS];  // the wreckage explosions throw: loaded once, kept
    for (int i = 0; i < DEBRIS; i++) {
        char path[32];
        snprintf(path, sizeof(path), "/cd/fx/debris%d.r2m", i);
        if (!load_ship(path, &pieces[i])) continue;
        GameBatch parts[8];
        const int count = pieces[i].batch_count < 8 ? pieces[i].batch_count : 8;
        for (int b = 0; b < count; b++)
            parts[b] = {pieces[i].batches[b].hdr, pieces[i].batches[b].verts, pieces[i].batches[b].count};
        game_debris(i, parts, count, pieces[i].radius);
    }
    load_menu("/cd/menu.txt");
    load_menu("/cd/hangar/hangar.txt");
    load_anim();
    mpos("symbol", &sym_x, &sym_y, 500, 250);

    Mode mode = SPLASH, back = TITLE, want = SPLASH;  // back: where Y goes from a level; want: where the fade goes
    int selected = 0, pending = -1, main_item = 0, option_item = 0, splash_item = 0;
    bool autoplay = true;  // the ship flies itself until the player touches the pad
    int going = -1;       // the entry to go into once the screen is black
    bool picked = false;  // a craft was chosen in the hangar for the mission about to start
    uint32_t held = 0;
    unsigned timed = 0;
    uint64_t since = 0, last = 0, idle = timer_ms_gettime64(), entered = 0;
    const int pick = read_pick();
    const bool tour = pick == ENTRIES;
    int start = tour ? 0 : pick;  // entry to go into now, or -1
    if (pick >= 0) mode = MENU;
    if (pick == -2) mode = TITLE;
    if (pick == -3) mode = OPTIONS;
    if (pick == -4) mode = MENU;
    char mission_song[8] = "t00", song[8] = "";
    for (unsigned frame = 0;; frame++) {
        maple_device_t* pad = maple_enum_type(0, MAPLE_FUNC_CONTROLLER);
        cont_state_t* st = pad ? (cont_state_t*)maple_dev_status(pad) : nullptr;
        uint32_t pressed = 0;
        if (st) {
            pressed = st->buttons & ~held;
            held = st->buttons;
        }
        const uint64_t now = timer_ms_gettime64();
        const char* wanted = mode == MISSION ? mission_song : "menu";
        if (strcmp(wanted, song)) {  // the screen's music: samples go to sound RAM
            snprintf(song, sizeof(song), "%s", wanted);
            music_play(song);
        }
        music_update();
        if (fade_dir > 0 && (fade += 0.12f) >= 1) {  // black: the next screen takes over
            fade = 1;
            fade_dir = -1;
            idle = now;
            if (mode == SPLASH) ui_title_free(), title_art = title_tried = false;
            if (want != SELECT && hangar_up) hangar_free();
            if (going >= 0) start = going, going = -1;
            mode = want;
            if (mode == SELECT) pending = -1, drop_art();
            if (mode == OPTIONS) option_item = 0;
        } else if (fade_dir < 0 && (fade -= 0.08f) <= 0) {
            fade = 0;
            fade_dir = 0;
        }
        if (fade_dir > 0) pressed = 0;  // no input while leaving
        if (tour && mode != MENU && now - entered > TOUR_SECONDS * 1000) {
            game_free();
            mode = MENU;
            start = (selected + 1) % (ENTRIES - 1);
        }
        if (start >= 0) {
            selected = start;
            start = -1;
            const Entry& e = entries[selected];
            drop_title();
            hangar_free();
            timed = 0;
            since = 0;
            last = 0;
            if ((e.path && !e.path[0]) || (!autoplay && !picked)) {  // the hangar first
                pending = e.path && !e.path[0] ? -1 : selected;
                mode = SELECT;
            } else if (game_start(e.path, e.phase, autoplay, e.label)) {
                if (!autoplay && choices[choice].parked < parked_count && parked[choices[choice].parked].model == 1
                        && load_ship(HANGAR "ywing_fly.r2m", &flown)) {
                    static GameBatch ywing[48];
                    const int parts = flown.batch_count < 48 ? flown.batch_count : 48;
                    for (int i = 0; i < parts; i++)
                        ywing[i] = {flown.batches[i].hdr, flown.batches[i].verts, flown.batches[i].count};
                    game_player_model(ywing, parts, flown.radius);
                }
                picked = false;
                const char* slash = e.path ? strrchr(e.path, '/') : nullptr;
                snprintf(mission_song, sizeof(mission_song), "t%02d", slash ? atoi(slash + 2) % 11 : 0);  // lNN_PP
                mode = MISSION;
                printf("red_two_dc: entry %d, %s\n", selected, e.label);
            } else {
                printf("red_two_dc: entry %d FAILED\n", selected);
                game_free();
                mode = MENU;
            }
            entered = timer_ms_gettime64();
            continue;
        }
        if (mode == SPLASH) {
            if (pressed & (CONT_DPAD_DOWN | CONT_DPAD_UP)) splash_item ^= 1;
            if ((pressed & (CONT_A | CONT_START)) && !fade_dir) want = splash_item ? OPTIONS : TITLE, fade_dir = 1;
            draw_splash(splash_item, frame);
            continue;
        }
        if (mode == TITLE) {
            if (pressed) idle = now;
            if (pressed & CONT_DPAD_DOWN) main_item = (main_item + 1) % 3;
            if (pressed & CONT_DPAD_UP) main_item = (main_item + 2) % 3;
            if ((pressed & CONT_B) && !fade_dir) want = SPLASH, fade_dir = 1;
            if (pressed & (CONT_A | CONT_START)) {
                if (main_item == 0) going = 0, want = mode, fade_dir = 1, autoplay = false, back = TITLE;
                else if (main_item == 1) want = MENU, fade_dir = 1;
                else if (main_item == 2) want = SELECT, fade_dir = 1;
            } else if (now - idle > IDLE_SECONDS * 1000) {
                start = 0, autoplay = true, back = TITLE;
            }
            draw_main(main_item, frame);
            continue;
        }
        if (mode == OPTIONS) {
            if (pressed) idle = now;
            if (pressed & CONT_DPAD_DOWN) option_item = (option_item + 1) % 7;
            if (pressed & CONT_DPAD_UP) option_item = (option_item + 6) % 7;
            if ((pressed & CONT_B) && !fade_dir) want = SPLASH, fade_dir = 1;
            if (pressed & (CONT_A | CONT_START)) {
                if (option_item == 2) game_set_debug(!game_debug());
                else if (option_item == 6) want = SPLASH, fade_dir = 1;
                else notice_until = now + 2500;
            }
            draw_options(option_item, frame);
            continue;
        }
        if (mode == MENU) {
            if (pressed) idle = now;
            if (pressed & CONT_DPAD_DOWN) selected = (selected + 1) % ENTRIES;
            if (pressed & CONT_DPAD_UP) selected = (selected + ENTRIES - 1) % ENTRIES;
            if (pressed & CONT_DPAD_RIGHT)
                selected = selected + MENU_ROWS < ENTRIES ? selected + MENU_ROWS : ENTRIES - 1;
            if (pressed & CONT_DPAD_LEFT) selected = selected > MENU_ROWS ? selected - MENU_ROWS : 0;
            if ((pressed & (CONT_A | CONT_START)) && !fade_dir) going = selected, want = mode, fade_dir = 1, autoplay = false, back = MENU;
            else if ((pressed & CONT_B) && !tour && pick < 0 && !fade_dir) want = TITLE, fade_dir = 1;
            else if (now - idle > IDLE_SECONDS * 1000 && (tour || pick >= 0)) start = 0, autoplay = true;
            draw_menu(selected, frame);
            continue;
        }
        if (mode == MISSION && (pressed & CONT_Y) && game_may_leave()) {
            game_free();
            mode = back;
            fade = 1, fade_dir = -1;  // the menu comes out of black
            idle = now;
            continue;
        }
        if (mode == MISSION) {
            const uint64_t wait_from = timer_us_gettime64();
            pvr_wait_ready();
            game_waited(timer_us_gettime64() - wait_from);
            float dt = last ? fminf((now - last) / 1000.0f, 0.1f) : 1.0f / 60;
            last = now;
            pvr_scene_begin();
            unsigned count = game_frame(st, pressed, dt);
            pvr_scene_finish();
            if (!since) since = timer_ms_gettime64();
            if (++timed == TOUR_FRAMES / 2) {
                printf("red_two_dc: entry %d %.1f fps, %u triangles\n", selected,
                       timed * 1000.0f / (float)(timer_ms_gettime64() - since), count);
                timed = 0;
                since = timer_ms_gettime64();
            }
            continue;
        }
        // the hangar
        if (!hangar_up && !hangar_load()) {
            mode = TITLE;
            continue;
        }
        hangar_dt = last ? fminf((now - last) / 1000.0f, 0.1f) : 1.0f / 60;
        last = now;
        const bool demo = pick >= 0;  // test discs: it shows each craft taking off
        if (takeoff < 0) {
            if (pressed & CONT_DPAD_RIGHT) hangar_turn(1);
            if (pressed & CONT_DPAD_LEFT) hangar_turn(-1);
            if ((pressed & (CONT_A | CONT_START)) || (demo && frame % TOUR_FRAMES == TOUR_FRAMES - 1)) takeoff = 0;
            if ((pressed & (CONT_B | CONT_Y)) && !fade_dir) want = pending >= 0 ? back : TITLE, fade_dir = 1;
        } else {
            takeoff = fminf(takeoff + 30 * hangar_dt, SCENE_FRAMES - 1);
            const bool over = takeoff >= SCENE_FRAMES - 1 || ((pressed & (CONT_A | CONT_START)) && takeoff > 2);
            if (over && pending >= 0 && !fade_dir) {  // to black over the end of the take-off, then the mission
                going = pending, picked = true, want = SELECT, fade_dir = 1;
            } else if (over && pending < 0) {  // only looking: back to the selector
                takeoff = -1;
                hangar_turn(demo ? 1 : 0);
            }
        }
        pvr_wait_ready();
        pvr_scene_begin();
        hangar_draw();
        pvr_list_begin(PVR_LIST_TR_POLY);
        ui_begin(true);
        if (takeoff < 0) {
            const bool y = parked[choices[choice].parked].model == 1;
            const char* name = y ? mtext("craftNames/YWING", "ALA-Y") : mtext("craftNames/XWING", "ALA-X");
            const char* title = mtext("selectCraft", "ELIGE NAVE");
            char line[48];
            snprintf(line, sizeof(line), "%s  %d/%u", name, choice + 1, (unsigned)choice_count);
            ui_box(0, 396, 640, 480, 0x90050810);
            ui_game_text(320 - ui_game_width(1.1f, title) / 2, 22, 0xFFFFD040, 1.1f, "%s", title);
            ui_game_text(320 - ui_game_width(1.0f, line) / 2, 408, 0xFFFFE070, 1.0f, "%s", line);
            ui_game_text(150, 448, 0xFF8090A0, 0.6f, "IZQ/DER: NAVE    A: DESPEGAR    B: VOLVER");
        }
        fade_quad();
        pvr_list_finish();
        pvr_scene_finish();

        // Average over a few seconds; the clock restarts after each load.
        if (!since) since = timer_ms_gettime64();
        if (++timed == TOUR_FRAMES / 2) {
            printf("red_two_dc: hangar %.1f fps\n", timed * 1000.0f / (float)(timer_ms_gettime64() - since));
            timed = 0;
            since = timer_ms_gettime64();
        }
    }
    hangar_free();
    return 0;
}
