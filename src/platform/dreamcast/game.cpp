// The game over any packed level. The first mission (three phases, level.py)
// is won or lost as the level file's own script says (script.cpp); the other
// levels (world.py) only ask for enemies shot down. Flight, weapons and enemy
// behaviour are ours. Untouched, the ship flies itself and cannot be hurt.
#include "game.h"
#include "effects.h"
#include "script.h"
#include "spline.h"
#include "terrain.h"
#include "ui.h"

#include <arch/arch.h>
#include <arch/timer.h>
#include <malloc.h>
#include <unistd.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NEAR_Z 2.0f
#define FAR_Z 1500.0f
#define SPACE_FAR_Z 6000.0f
#define GOAL 20  // at most this many enemies to win a level without rules
#define FOCAL 440.0f
#define NEAR_TILE 320.0f
#define TRENCH_FLOOR -70.0f
#define TRENCH_HALF 24.0f
#define PI 3.14159265f

enum { TILES = 32, M_TURRET = 2 * TILES, M_TOWER, M_SHIP, M_TIE, M_BARRIER, M_PORT, M_TIE_MID, M_TIE_FAR,
       M_XWING_MID, M_XWING_FAR, M_YWING, M_YWING_FAR, M_FALCON, M_VADER, MISSION_MODELS };
#define MAX_MODELS 160
#define WORLD_SHIP (2 * TILES)  // the player's craft in a world.py file
#define WORLD_SKY (WORLD_SHIP + 1)  // its sky dome, sized to the far plane (may be empty)
enum { START, TURRET, TOWER, BARRIER, PORT, FLIGHT, RESTART, GROUP, PACE, LEAVE, TIE, CRAFT, TARGET, SHOOTER };
enum { XWING, YWING, FALCON, VADER, ESCORT };  // craft of a GROUP, as in level.py
#define UNIT_OF 0x10000u  // as in level.py
#define PORT_BIT 13       // the event the trench script waits for

struct Vertex {  // as written by level.py
    float x, y, z, u, v;
    uint32_t argb, end;
};

struct Batch {
    pvr_poly_hdr_t hdr;
    const Vertex* verts;
    uint32_t count;
};

struct Model {
    Batch* batches;
    int count;
    float radius, low;
};

struct Thing {
    int kind, hp;
    float x, y, z, yaw, pitch, wait;
    int flight;  // of a fighter: the object index of its flight
    int path;    // the spline it follows, or -1
    float u, ox, oy, oz;  // where on it, and its place in the formation
    bool moving;
    int craft;  // of a CRAFT
    int model;  // of a world.py level: its near model, the next one is the far one
    int id;     // of a world.py level: the number the rules call it by
    int full;   // of a flight or a target: what it began with, for what is left of it
};

struct Bolt {
    float x, y, z, vx, vy, vz, life;
    bool ours;
    bool harmless;  // an ally's: for show
};

struct View {
    float right, up, fwd, u, v;
    uint32_t argb;
};

struct Matrix {  // model space to camera space
    float x[3], y[3], z[3], at[3];
};

static uint8_t* file;
static Model models[MAX_MODELS];
static pvr_ptr_t textures[128];
static int texture_count;
static int grid_w, grid_d;
static float origin_x, origin_z, cell;
static const uint8_t* tiles;

#define MAX_THINGS 600
#define MAX_BOLTS 96
static Thing things[MAX_THINGS];
#define MAX_PATHS 128
static Spline paths[MAX_PATHS];
struct Route {  // what the level says happens along a path
    float pace_at, pace, leave_at;
    bool blows;
};
static Route routes[MAX_PATHS];
static int thing_count;
static Bolt bolts[MAX_BOLTS];
#define MAX_BLASTS 24
struct Blast {
    float x, y, z, size, age, life;
};
static Blast blasts[MAX_BLASTS];
static float hit_wait, flyby_wait;  // so that a sound is not restarted each frame

struct Piece {  // scenery, as written by world.py
    uint32_t model;
    float x, y, z, yaw;
};
static const Piece* scenery;
static int scenery_count;
static bool world, relief;  // a level without rules; ground with relief
static const char* level_path;
static float low_x, high_x, low_z, high_z, ceiling, far_z;
static int goal, kills, ship_model;
static bool by_script;  // a world.py level whose own rules say when it is won
static int16_t slot[4096];  // the object each number the rules use belongs to, or -1
struct Spot {  // a place the rules measure from
    uint32_t id;
    float x, y, z;
};
static const Spot* spots;
static int spot_count, player_id;

static int phase;
static Script script;
static float px, py, pz, pyaw, ppitch, roll, speed, health, cooldown, banner_time;
static float torpedo_x, torpedo_y, torpedo_z, torpedo_life;
static bool demo, paused;
static int ending;  // 0 flying, 1 phase won, -1 shot down, 2 mission won

static float cam_x, cam_y, cam_z, cam_sy, cam_cy, cam_sp, cam_cp;
static unsigned triangles;
static uint64_t profile[5];  // us in the last second: update, script, ground, scene, hud

static pvr_poly_hdr_t flat_hdr, hud_hdr;
static char banner_text[64];
static bool debug_on = true;  // the meter over the game, as in the Carmageddon port; L+R+B toggles it
static uint64_t waited_us;    // time the main loop spent waiting for the PVR, for the CPU load
static unsigned shot_fps, shot_cpu;

// ---------------------------------------------------------------- loading

// The lowest the player can be there.
static float ground(float x, float z) {
    if (relief) return terrain_height(x, z) + 5;
    const int column = (int)((x - origin_x) / cell), row = (int)((z - origin_z) / cell);
    if (column < 0 || column >= grid_w || row < 0 || row >= grid_d) return grid_w ? 5 : -1e9f;
    return fminf(models[tiles[row * grid_w + column] & (TILES - 1)].low, 0.0f) + 5;
}

static bool is_trench(int column, int row) {
    if (column < 0 || column >= grid_w || row < 0 || row >= grid_d) return false;
    return models[tiles[row * grid_w + column] & 63 & (TILES - 1)].low < -40;
}

static const char* loading_label;

static bool parse(const uint8_t* p, const uint8_t* end, const TerrainLook& look) {
    struct { char magic[4]; uint32_t textures, models, width, depth; float x, z, cell; uint32_t things; } head;
    if (end - p < (int)sizeof(head)) return false;
    memcpy(&head, p, sizeof(head));
    p += sizeof(head);
    if (memcmp(head.magic, "R2L2", 4) || head.textures > 128
            || (world ? head.models > MAX_MODELS || head.models <= WORLD_SHIP : head.models != MISSION_MODELS)
            || head.width > 1024 || head.depth > 1024 || head.things >= MAX_THINGS - 16)
        return false;

    uint16_t sizes[128][2];
    bool vq[128], mips[128];  // the width carries 0x8000 when the texture is VQ: codebook (2 KB) and one byte per 2x2 texels
    for (uint32_t i = 0; i < head.textures; i++) {
        ui_loading(0.35f + 0.4f * i / head.textures, loading_label);
        if (end - p < 4) return false;
        memcpy(sizes[i], p, 4);
        p += 4;
        vq[i] = sizes[i][0] & 0x8000;
        mips[i] = sizes[i][0] & 0x4000;  // a byte per 2x2 texels of every level, then one for 1x1
        sizes[i][0] &= 0x3FFF;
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
        textures[texture_count++] = texture;
        p += bytes;
    }
    for (int m = 0; m < (int)head.models; m++) {
        if (m % 8 == 0) ui_loading(0.75f + 0.2f * m / head.models, loading_label);
        uint32_t count;
        if (end - p < 4) return false;
        memcpy(&count, p, 4);
        p += 4;
        if (count > 128) return false;
        Model& model = models[m];
        model.batches = (Batch*)memalign(32, (count ? count : 1) * sizeof(Batch));
        if (!model.batches) return false;
        for (uint32_t b = 0; b < count; b++) {
            struct { int32_t texture; uint32_t count; } batch;
            if (end - p < (int)sizeof(batch)) return false;
            memcpy(&batch, p, sizeof(batch));
            p += sizeof(batch);
            if (batch.texture >= texture_count || batch.count > (size_t)(end - p) / sizeof(Vertex))
                return false;
            pvr_poly_cxt_t cxt;
            if (batch.texture < 0)
                pvr_poly_cxt_col(&cxt, PVR_LIST_OP_POLY);
            else
                pvr_poly_cxt_txr(&cxt, PVR_LIST_OP_POLY,
                                 PVR_TXRFMT_RGB565 | PVR_TXRFMT_TWIDDLED | (vq[batch.texture] ? PVR_TXRFMT_VQ_ENABLE : 0),
                                 sizes[batch.texture][0], sizes[batch.texture][1],
                                 textures[batch.texture], PVR_FILTER_BILINEAR);
            if (batch.texture >= 0 && mips[batch.texture]) cxt.txr.mipmap = PVR_MIPMAP_ENABLE;
            cxt.gen.culling = PVR_CULLING_NONE;
            Batch& out = model.batches[model.count++];
            pvr_poly_compile(&out.hdr, &cxt);
            out.verts = (const Vertex*)p;
            out.count = batch.count;
            for (uint32_t i = 0; i < batch.count; i++) {
                const Vertex& v = out.verts[i];
                model.radius = fmaxf(model.radius, sqrtf(v.x * v.x + v.y * v.y + v.z * v.z));
                model.low = fminf(model.low, v.y);
            }
            p += batch.count * sizeof(Vertex);
        }
    }
    grid_w = head.width;
    grid_d = head.depth;
    origin_x = head.x;
    origin_z = head.z;
    cell = head.cell;
    size_t cells = (grid_w * grid_d + 3) & ~3;
    if ((size_t)(end - p) < cells + head.things * 20) return false;
    tiles = p;
    p += cells;
    px = pz = 0;
    py = 120;
    kills = goal = 0;
    pyaw = 0;
    memset(slot, -1, sizeof(slot));
    spot_count = 0;
    player_id = -1;
    for (uint32_t i = 0; i < head.things; i++, p += 20) {
        struct { uint32_t kind; float x, y, z, yaw; } in;
        memcpy(&in, p, 20);
        const int ships = in.kind >> 8 & 127;
        const bool asleep = in.kind >> 15 & 1;  // a rule will start it
        const int path = (int)(in.kind >> 16 & 255) - 1;
        const int model = in.kind >> 24;
        in.kind &= 255;
        if (model && model >= (int)head.models - 1) return false;
        if (in.kind == START) px = in.x, py = in.y, pz = in.z, pyaw = in.yaw;
        // every object keeps its place, dead or not: the rules name them by index
        Thing t = {(int)in.kind, 0, in.x, in.y, in.z, in.yaw, 0, (float)(rand() % 100) / 50, -1, path};
        t.model = model;
        if (t.kind == TURRET || t.kind == BARRIER || t.kind == PORT || t.kind == SHOOTER) t.hp = 2;
        if (t.kind == TOWER) t.hp = 14;
        if (t.kind == TARGET) t.hp = 4;
        if (t.kind == FLIGHT || t.kind == GROUP) t.hp = asleep ? -ships : ships;
        t.full = abs(t.hp);
        if (t.kind >= GROUP && t.kind <= LEAVE) t.craft = (int)in.yaw, t.yaw = in.yaw;  // not an angle there
        if (t.kind == TARGET || t.kind == SHOOTER) goal++;
        if (t.kind == FLIGHT && !asleep) goal += ships;
        things[thing_count++] = t;
    }
    goal = goal < GOAL ? goal : GOAL;
    if (world) {
        const size_t bytes = (2 * head.things + 3) & ~3u;
        if ((size_t)(end - p) < bytes) return false;
        for (uint32_t i = 0; i < head.things; i++) {
            memcpy(&things[i].id, p + 2 * i, 2);
            if (things[i].id < 4096 && slot[things[i].id] < 0) slot[things[i].id] = (int16_t)i;
            if (things[i].kind == START) player_id = things[i].id;
        }
        p += bytes;
        uint32_t places;
        if (end - p < 4) return false;
        memcpy(&places, p, 4);
        p += 4;
        if (places > (size_t)(end - p) / sizeof(Spot)) return false;
        spots = (const Spot*)p;
        spot_count = places;
        p += places * sizeof(Spot);
    }
    uint32_t rules;
    if (end - p < 4) return false;
    memcpy(&rules, p, 4);
    p += 4;
    by_script = world && (rules >> 31);
    rules &= 0x7FFFFFFFu;
    for (uint32_t i = 0; i < rules; i++) {
        struct { uint32_t owner, bytes; } rule;
        if (end - p < (int)sizeof(rule)) return false;
        memcpy(&rule, p, sizeof(rule));
        p += sizeof(rule);
        if (rule.bytes > (size_t)(end - p) || !script.add(rule.owner, p, rule.bytes)) return false;
        p += rule.bytes;
    }
    uint32_t count;
    if (end - p < 4) return false;
    memcpy(&count, p, 4);
    p += 4;
    if (count > MAX_PATHS) return false;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t points;
        if (end - p < 4) return false;
        memcpy(&points, p, 4);
        p += 4;
        if (points < 4 || points > (size_t)(end - p) / 12) return false;
        paths[i] = {(const float*)p, (int)points};
        p += points * 12;
        routes[i] = {1e9f, 0, (float)(points - 3), false};
    }
    for (int i = 0; i < thing_count; i++) {
        const Thing& t = things[i];
        if ((t.kind != PACE && t.kind != LEAVE) || t.path < 0 || t.path >= (int)count) continue;
        const float u = paths[t.path].nearest(t.x, t.y, t.z);
        if (t.kind == PACE)
            routes[t.path].pace_at = u, routes[t.path].pace = t.yaw;
        else
            routes[t.path].leave_at = u, routes[t.path].blows = t.yaw > 0;
    }
    // the fighters of each flight
    for (int i = 0, placed = thing_count; i < placed; i++) {
        if (things[i].kind != FLIGHT && things[i].kind != GROUP) continue;
        const Thing f = things[i];
        const int path = f.path < (int)count ? f.path : -1;
        float from = path < 0 ? 0 : paths[path].nearest(f.x, f.y, f.z);
        // flights the level places on the same spot would fly inside each other
        for (int j = 0; j < i; j++)
            if (things[j].kind == FLIGHT && things[j].path == path && fabsf(things[j].x - f.x) < 50) from += 0.2f;
        for (int k = 0; k < abs(f.hp) && thing_count < MAX_THINGS; k++) {
            Thing& t = things[thing_count++];
            const int strong = f.kind == GROUP && f.craft < VADER ? 6 : 2;  // an ally takes some hits
            t = {TIE, f.hp < 0 ? -strong : strong, f.x + (k & 1) * 30, f.y + (k >> 1) * 20, f.z + k * 15, f.yaw, 0, 1, i, path};
            if (f.kind == GROUP) t.kind = CRAFT, t.craft = f.craft;
            t.model = f.model;
            if (path < 0) continue;
            // on a path they keep close: the trench is narrow
            t.ox = f.hp > 1 ? (k & 1) * 16.0f - 8 : 0;
            t.oy = (k >> 1) * 9.0f;
            t.u = fmaxf(from - k * 0.04f, 0);
            float pos[3], along[3];
            paths[path].at(t.u, pos, along);
            t.yaw = atan2f(along[0], along[2]);
            t.x = pos[0] + t.ox * cosf(t.yaw);
            t.y = pos[1] + t.oy;
            t.z = pos[2] - t.ox * sinf(t.yaw);
        }
    }
    if (world) {
        uint32_t pieces;
        if (end - p < 4) return false;
        memcpy(&pieces, p, 4);
        p += 4;
        if (pieces > (size_t)(end - p) / sizeof(Piece)) return false;
        scenery = (const Piece*)p;
        scenery_count = pieces;
        p += pieces * sizeof(Piece);
        for (int i = 0; i < scenery_count; i++)
            if (scenery[i].model >= head.models - 1) return false;
        struct { uint32_t width, depth; float cell, step, lift; } field;
        if (end - p < (int)sizeof(field)) return false;
        memcpy(&field, p, sizeof(field));
        p += sizeof(field);
        if (field.width) {
            if (field.depth > 1025 || field.width > 1025 || (size_t)(end - p) < 2 * field.width * field.depth
                    || !terrain_set(p, field.width, field.depth, field.cell, field.step, field.lift, look))
                return false;
            relief = true;
        }
    }

    // how far the player can go
    if (grid_w) {
        low_x = origin_x + 60, high_x = origin_x + grid_w * cell - 60;
        low_z = origin_z + 30, high_z = origin_z + grid_d * cell - 30;
    } else {
        low_x = high_x = px, low_z = high_z = pz;
        for (int i = 0; i < thing_count; i++) {
            low_x = fminf(low_x, things[i].x), high_x = fmaxf(high_x, things[i].x);
            low_z = fminf(low_z, things[i].z), high_z = fmaxf(high_z, things[i].z);
        }
        low_x -= 1500, high_x += 1500, low_z -= 1500, high_z += 1500;
    }
    ceiling = 450;
    if (world) {
        ceiling = py + 600;
        for (int i = 0; i < thing_count; i++) ceiling = fmaxf(ceiling, things[i].y + 400);
        py = fmaxf(py, ground(px, pz) + 40);
        ceiling = fmaxf(ceiling, py + 400);
    }
    return true;
}

void game_free(void) {
    engine(false);
    terrain_free();
    relief = false;
    scenery_count = 0;
    if (!file) return;
    pvr_wait_render_done();
    for (int i = 0; i < texture_count; i++) pvr_mem_free(textures[i]);
    for (Model& m : models) {
        free(m.batches);
        m = {};
    }
    free(file);
    file = nullptr;
    texture_count = thing_count = 0;
}

static void banner(const char* line, float seconds);

// What the rules ask about an object: where it is and how much is left of it.
static bool where_is(uint16_t id, float at[3]) {
    if (id == player_id) return at[0] = px, at[1] = py, at[2] = pz, true;
    if (id < 4096 && slot[id] >= 0) {
        const Thing& t = things[slot[id]];
        return at[0] = t.x, at[1] = t.y, at[2] = t.z, true;
    }
    for (int i = 0; i < spot_count; i++)  // few, and sorted: a plain scan does
        if (spots[i].id == id) return at[0] = spots[i].x, at[1] = spots[i].y, at[2] = spots[i].z, true;
    return false;
}

static int health_of(uint16_t id) {
    if (id == player_id) return health <= 0 ? 0 : health < 1 ? 1 : (int)health;
    if (id >= 4096 || slot[id] < 0) return -1;
    const Thing& t = things[slot[id]];
    if (t.hp < 0) return -1;
    if (t.hp == 0) return 0;
    const int percent = t.full > 0 ? t.hp * 100 / t.full : 100;
    return percent < 1 ? 1 : percent;
}

// A flight is where its fighters are: the last one that still flies.
static void follow_flights(void) {
    for (int i = 0; i < thing_count; i++) {
        const Thing& t = things[i];
        if (t.flight >= 0 && t.hp > 0) things[t.flight].x = t.x, things[t.flight].y = t.y, things[t.flight].z = t.z;
    }
}

// The flights that the rules have started since last time come in.
static void start_flights(void) {
    for (int n = 0; n < script.wakes; n++)
        for (int i = 0; i < thing_count; i++) {
            if (things[i].id != script.wake[n] || (things[i].kind != FLIGHT && things[i].kind != GROUP)
                    || things[i].hp >= 0)
                continue;
            things[i].hp = -things[i].hp;
            for (int k = 0; k < thing_count; k++)
                if (things[k].flight == i && things[k].hp < 0) things[k].hp = -things[k].hp;
        }
    script.wakes = 0;
}

static bool load_phase(int number) {
    static const char* paths[3] = {"/cd/phase01.r2l", "/cd/phase02.r2l", "/cd/phase03.r2l"};
    static const TerrainLook looks[] = {
        {0xDEB276, 0xCCB899, 0x5A82B8, 0},  // desert
        {0xE8EEF4, 0xC8D4E0, 0x7890B0, 1},  // snow
        {0x5C7840, 0x90A8A0, 0x5078A8, 2},  // forest
        {0x706860, 0x585060, 0x181828, 3},  // rock under a dark sky
    };
    const char* path = world ? level_path : paths[number];
    const char* name = strrchr(path, '/') + 1;  // "lNN_PP.r2l"
    const TerrainLook& look = looks[!strncmp(name, "l00", 3) ? 0 : !strncmp(name, "l03", 3) ? 1
                                    : !strncmp(name, "l06", 3) || !strncmp(name, "l17", 3) ? 2 : 3];
    game_free();
    script.reset();
    script.where = world ? where_is : nullptr;  // the first mission's rules never asked
    script.health = world ? health_of : nullptr;
    ui_loading(0.05f, loading_label);
    file_t f = fs_open(path, O_RDONLY);
    if (f < 0) return false;
    size_t size = fs_total(f);
    file = size < 6 * 1024 * 1024 ? (uint8_t*)memalign(32, size) : nullptr;
    bool ok = file != nullptr;
    for (size_t done = 0; ok && done < size;) {  // in pieces, so the bar moves while the disc reads
        const size_t piece = size - done < 262144 ? size - done : 262144;
        ok = fs_read(f, file + done, piece) == (ssize_t)piece;
        done += piece;
        ui_loading(0.05f + 0.3f * done / size, loading_label);
    }
    fs_close(f);
    if (!ok || !parse(file, file + size, look)) {
        printf("red_two_dc: %s FAILED\n", path);
        game_free();
        return false;
    }
    phase = number;
    ppitch = roll = 0;
    speed = 90;
    health = 100;
    ending = 0;
    cooldown = torpedo_life = 0;
    memset(bolts, 0, sizeof(bolts));
    memset(blasts, 0, sizeof(blasts));
    follow_flights();
    script.update(0);  // the level's own setup rules
    start_flights();
    static const char* orders[3] = {"DESTRUYE LAS TORRES DEFLECTORAS", "DERRIBA LAS ESCUADRILLAS",
                                    "TORPEDO (X) AL FINAL DE LA TRINCHERA"};
    ui_loading(1.0f, loading_label);
    ui_loading_end();
    ship_model = world ? WORLD_SHIP : M_SHIP;
    far_z = world && !relief && !grid_w ? SPACE_FAR_Z : FAR_Z;
    if (!world) {
        banner(orders[number], 5);
    } else {
        char line[48];
        if (by_script) snprintf(line, sizeof(line), "CUMPLE LOS OBJETIVOS");
        else snprintf(line, sizeof(line), goal ? "DERRIBA %d ENEMIGOS" : "EXPLORA EL NIVEL", goal);
        banner(line, 5);
    }
    printf("red_two_dc: %s, %d things, %d scenery, goal %d, %u KB video memory free\n", name, thing_count,
           scenery_count, goal, (unsigned)(pvr_mem_available() / 1024));
    return true;
}

// ---------------------------------------------------------------- drawing

static void banner(const char* line, float seconds) {
    snprintf(banner_text, sizeof(banner_text), "%s", line);
    banner_time = seconds;
}

static void emit(float x, float y, float inv, float u, float v, uint32_t argb, bool end) {
    pvr_vertex_t out = {};
    out.flags = end ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX;
    out.x = x;
    out.y = y;
    out.z = inv;
    out.u = u;
    out.v = v;
    out.argb = argb;
    pvr_prim(&out, sizeof(out));
}

static void project(const View& v, bool end) {
    float inv = 1.0f / v.fwd;
    emit(320.0f + FOCAL * v.right * inv, 240.0f - FOCAL * v.up * inv, inv, v.u, v.v, v.argb, end);
}

// A triangle that may cross the near plane: cut it there.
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
            out[n++] = {p.right + t * (q.right - p.right), p.up + t * (q.up - p.up), NEAR_Z,
                        p.u + t * (q.u - p.u), p.v + t * (q.v - p.v), p.argb};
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

// The camera's turn applied to a world direction.
static void to_camera(float dx, float dy, float dz, float out[3]) {
    float ahead = dx * cam_sy + dz * cam_cy;
    out[0] = dz * cam_sy - dx * cam_cy;
    out[1] = dy * cam_cp + ahead * cam_sp;
    out[2] = ahead * cam_cp - dy * cam_sp;
}

static bool visible(const float c[3], float radius) {
    return c[2] + radius >= NEAR_Z && c[2] - radius <= far_z
        && fabsf(c[0]) - radius * 1.3f <= c[2] * (320.0f / FOCAL)
        && fabsf(c[1]) - radius * 1.3f <= c[2] * (240.0f / FOCAL);
}

static void draw(int id, float x, float y, float z, float yaw, float pitch, float bank) {
    const Model& model = models[id];
    if (!model.count) return;
    Matrix m;
    to_camera(x - cam_x, y - cam_y, z - cam_z, m.at);
    if (!visible(m.at, model.radius)) return;
    const float sy = sinf(yaw), cy = cosf(yaw), sp = sinf(pitch), cp = cosf(pitch);
    const float sr = sinf(bank), cr = cosf(bank);
    // roll, then pitch (nose down is positive), then yaw, of each model axis
    float* column[3] = {m.x, m.y, m.z};
    const float axis[3][3] = {{cr, sr, 0}, {-sr, cr, 0}, {0, 0, 1}};
    for (int i = 0; i < 3; i++) {
        float ax = axis[i][0], ay = axis[i][1] * cp - axis[i][2] * sp, az = axis[i][1] * sp + axis[i][2] * cp;
        to_camera(ax * cy + az * sy, ay, az * cy - ax * sy, column[i]);
    }
    const bool front = m.at[2] - model.radius > NEAR_Z;

    for (int b = 0; b < model.count; b++) {
        const Batch& batch = model.batches[b];
        pvr_prim(&batch.hdr, sizeof(batch.hdr));
        View last[3];
        int have = 0;
        for (uint32_t i = 0; i < batch.count; i++) {
            const Vertex& s = batch.verts[i];
            View v = {m.at[0] + m.x[0] * s.x + m.y[0] * s.y + m.z[0] * s.z,
                      m.at[1] + m.x[1] * s.x + m.y[1] * s.y + m.z[1] * s.z,
                      m.at[2] + m.x[2] * s.x + m.y[2] * s.y + m.z[2] * s.z, s.u, s.v, s.argb};
            if (front) {
                project(v, s.end);
                if (++have >= 3) triangles++;
            } else {
                last[0] = last[1];
                last[1] = last[2];
                last[2] = v;
                if (++have >= 3) clipped(last[0], last[1], last[2]);
            }
            if (s.end) have = 0;
        }
    }
}

// A model of a world.py level: the far one past a distance that grows with its
// size, nothing past `reach`. d is the distance squared.
static void draw_far(int id, float x, float y, float z, float yaw, float pitch, float d, float reach) {
    const float radius = models[id].radius, close = fmaxf(radius * 20, 400.0f);
    reach = fminf(fmaxf(radius * 40, 700.0f), reach);
    if (d < reach * reach) draw(d < close * close ? id : id + 1, x, y, z, yaw, pitch, 0);
}

static void quad(float x0, float y0, float x1, float y1, float inv, uint32_t argb) {
    emit(x0, y1, inv, 0, 0, argb, false);
    emit(x0, y0, inv, 0, 0, argb, false);
    emit(x1, y1, inv, 0, 0, argb, false);
    emit(x1, y0, inv, 0, 0, argb, true);
}

static void stars(void) {
    pvr_prim(&flat_hdr, sizeof(flat_hdr));
    uint32_t seed = 12345;
    for (int i = 0; i < 260; i++) {
        float d[3], c[3];
        for (int k = 0; k < 3; k++) {
            seed = seed * 1103515245 + 12345;
            d[k] = (float)((seed >> 8) % 2001) - 1000;
        }
        to_camera(d[0], d[1], d[2], c);
        if (c[2] < 50) continue;
        float x = 320 + FOCAL * c[0] / c[2], y = 240 - FOCAL * c[1] / c[2];
        if (x < 0 || x > 638 || y < 0 || y > 478) continue;
        quad(x, y, x + 2, y + 2, 1e-6f, 0xFFC0C8D8);  // behind everything
    }
}

static void draw_bolt(const Bolt& b) {
    float a[3], c[3];
    to_camera(b.x - cam_x, b.y - cam_y, b.z - cam_z, a);
    to_camera(b.x - b.vx * 0.025f - cam_x, b.y - b.vy * 0.025f - cam_y, b.z - b.vz * 0.025f - cam_z, c);
    if (a[2] < NEAR_Z || c[2] < NEAR_Z) return;
    float ia = 1 / a[2], ic = 1 / c[2];
    float x0 = 320 + FOCAL * a[0] * ia, y0 = 240 - FOCAL * a[1] * ia;
    float x1 = 320 + FOCAL * c[0] * ic, y1 = 240 - FOCAL * c[1] * ic;
    float dx = x1 - x0, dy = y1 - y0, n = sqrtf(dx * dx + dy * dy);
    float w = fminf(fmaxf(FOCAL * 0.5f * ic, 1.5f), 6.0f);
    float ox = n > 0.5f ? -dy / n * w : w, oy = n > 0.5f ? dx / n * w : 0;
    uint32_t color = b.ours ? 0xFFFF5040 : 0xFF60FF60;
    emit(x0 + ox, y0 + oy, ia, 0, 0, color, false);
    emit(x0 - ox, y0 - oy, ia, 0, 0, color, false);
    emit(x1 + ox, y1 + oy, ic, 0, 0, color, false);
    emit(x1 - ox, y1 - oy, ic, 0, 0, color, true);
    triangles += 2;
}

// ---------------------------------------------------------------- rules

static const Thing* objective(void) {
    const Thing* best = nullptr;
    float near = 1e12f;
    const int wanted = phase == 0 ? TOWER : phase == 1 ? TIE : PORT;
    for (int i = 0; i < thing_count; i++) {
        const Thing& t = things[i];
        const bool enemy = world ? t.kind == TIE || t.kind == TARGET || t.kind == SHOOTER : t.kind == wanted;
        if (!enemy || t.hp <= 0) continue;
        float d = (t.x - px) * (t.x - px) + (t.z - pz) * (t.z - pz);
        if (d < near) near = d, best = &t;
    }
    return best;
}

static void shoot(float x, float y, float z, float tx, float ty, float tz, float velocity, bool ours, bool harmless = false) {
    float dx = tx - x, dy = ty - y, dz = tz - z, n = sqrtf(dx * dx + dy * dy + dz * dz);
    if (n < 1) return;
    for (Bolt& b : bolts)
        if (b.life <= 0) {
            float s = velocity / n;
            b = {x, y, z, dx * s, dy * s, dz * s, ours ? 1.0f : 2.5f, ours, harmless};
            return;
        }
}

// How loud something at that place is for the player.
static float heard(float x, float y, float z) {
    const float d = sqrtf((x - px) * (x - px) + (y - py) * (y - py) + (z - pz) * (z - pz));
    return 1 - d / 900;
}

static void explode(float x, float y, float z, float size, float life = 1.2f) {
    Blast* slot = blasts;
    for (Blast& b : blasts)
        if (b.life - b.age < slot->life - slot->age) slot = &b;
    *slot = {x, y, z, size, 0, life};
}

// How big a thing is, for hitting it and blowing it up.
static float bulk(const Thing& t) {
    return world ? fminf(fmaxf(models[t.model].radius * 0.5f, 9.0f), 120.0f) : 9;
}

static float wrap(float a) {
    while (a > PI) a -= 2 * PI;
    while (a < -PI) a += 2 * PI;
    return a;
}

static float approach(float from, float to, float step) {
    float d = wrap(to - from);
    return from + fminf(fmaxf(d, -step), step);
}

// Moves a ship along its path; false once it has got to where the path ends.
static bool fly(Thing& t, float velocity, float dt) {
    const Spline& path = paths[t.path];
    const Route& route = routes[t.path];
    const bool loop = path.closed();
    if (t.u > route.pace_at) velocity = fmaxf(velocity, route.pace);
    float pos[3], along[3];
    path.at(t.u, pos, along);
    t.u += velocity * dt / fmaxf(sqrtf(along[0] * along[0] + along[1] * along[1] + along[2] * along[2]), 1.0f);
    if (!loop && t.u >= route.leave_at) return false;
    if (loop && t.u >= path.count - 3) t.u -= path.count - 3;
    path.at(t.u, pos, along);
    t.yaw = atan2f(along[0], along[2]);
    t.pitch = atan2f(-along[1], sqrtf(along[0] * along[0] + along[2] * along[2]));
    t.x = pos[0] + t.ox * cosf(t.yaw);
    t.y = pos[1] + t.oy;
    t.z = pos[2] - t.ox * sinf(t.yaw);
    return true;
}

static bool ally(const Thing& t) { return t.kind == CRAFT && t.craft < VADER; }

// The ally closest to an enemy, if it is near enough to be shot at.
static const Thing* near_ally(const Thing& from, float range) {
    const Thing* best = nullptr;
    for (int i = 0; i < thing_count; i++) {
        const Thing& a = things[i];
        if (!ally(a) || a.hp <= 0 || !a.moving) continue;
        const float dx = a.x - from.x, dy = a.y - from.y, dz = a.z - from.z, d = dx * dx + dy * dy + dz * dz;
        if (d < range * range) range = sqrtf(d), best = &a;
    }
    return best;
}

static void hurt(float amount) {
    if (demo || ending) return;
    health -= amount;
    if (hit_wait <= 0) sound(SND_HIT, 0.7f), hit_wait = 0.3f;
    if (health <= 0) {
        explode(px, py, pz, 14, 2);
        sound(SND_BLAST);
        health = 0;
        ending = -1;
        banner("NAVE DESTRUIDA - START REINTENTA", 1e9f);
    }
}

// The demo pilot: where to point and whether to shoot.
static void autopilot(float& turn, float& dive, bool& fire, bool& torpedo) {
    static int leaving;  // frames left flying away from the target
    const Thing* t = objective();
    float want_yaw = pyaw, want_y = 110;
    fire = true;
    torpedo = false;
    if (world) {
        float aim = 0, d = 0;
        want_y = py;
        if (t) {
            const float dx = t->x - px, dz = t->z - pz;
            d = sqrtf(dx * dx + dz * dz);
            aim = atan2f(dx, dz);
            if (d < 90 + bulk(*t) && !leaving) leaving = 180;
            if (leaving) leaving = d > 400 ? 0 : leaving - 1;
            want_yaw = leaving ? aim + PI : aim;
            want_y = leaving ? t->y + 80 : t->y + (t->kind == TIE ? 0 : bulk(*t) * 0.5f);
        }
        want_y = fmaxf(want_y, ground(px + sinf(pyaw) * 120, pz + cosf(pyaw) * 120) + 40);
        fire = t && fabsf(wrap(aim - pyaw)) < 0.25f && d < 600;
    } else if (phase == 2) {
        want_yaw = atan2f(150, -pz * 6);  // along +x, pulled back to the middle
        want_y = -35;
        for (int i = 0; i < thing_count; i++)
            if (things[i].kind == BARRIER && things[i].x > px - 40 && things[i].x < px + 260) want_y = 30;
        torpedo = t && t->x - px < 350 && t->x > px;
    } else if (t) {
        float dx = t->x - px, dz = t->z - pz, d = sqrtf(dx * dx + dz * dz);
        if (d < 140 && !leaving) leaving = 240;
        if (leaving) leaving = d > 420 ? 0 : leaving - 1;
        // away is toward the middle of the map: the edges would hold the ship
        float away = atan2f(origin_x + grid_w * cell / 2 - px, origin_z + grid_d * cell / 2 - pz);
        want_yaw = leaving ? away : atan2f(dx, dz);
        float height = t->kind == TOWER ? 80 : t->y;
        want_y = leaving || d > 600 ? 170 : height;
        fire = fabsf(wrap(atan2f(dx, dz) - pyaw)) < 0.25f && d < 600;
    }
    turn = fminf(fmaxf(wrap(want_yaw - pyaw) * 2, -1.0f), 1.0f);
    float want_pitch = atan2f(py - want_y, 220);
    dive = fminf(fmaxf((want_pitch - ppitch) * 3, -1.0f), 1.0f);
}

static void update(const cont_state_t* pad, uint32_t pressed, float dt) {
    int jx = 0, jy = 0;
    bool fire = false, torpedo = false, boost = false, brake = false;
    if (pad) {
        jx = abs(pad->joyx) > 16 ? pad->joyx : 0;
        jy = abs(pad->joyy) > 16 ? pad->joyy : 0;
        if (jx || jy || (pad->buttons & (CONT_A | CONT_B | CONT_X)) || pad->ltrig > 20 || pad->rtrig > 20)
            demo = false;
        fire = pad->buttons & CONT_A;
        torpedo = pressed & CONT_X;
        boost = pad->rtrig > 20;
        brake = pad->ltrig > 20;
    }
    float turn = -jx / 128.0f, dive = -jy / 128.0f;  // stick back climbs
    if (demo) autopilot(turn, dive, fire, torpedo);

    pyaw = wrap(pyaw + turn * 1.3f * dt);
    float target_pitch = dive * 0.8f;
    if (demo) ppitch += dive * 1.2f * dt;
    else ppitch += (target_pitch - ppitch) * fminf(4 * dt, 1.0f);
    ppitch = fminf(fmaxf(ppitch, -0.9f), 0.9f);
    roll += (turn * 0.7f - roll) * fminf(5 * dt, 1.0f);
    speed = boost || (demo && !world && phase == 2) ? 170 : brake ? 45 : 90;

    const float cp = cosf(ppitch), fx = sinf(pyaw) * cp, fy = -sinf(ppitch), fz = cosf(pyaw) * cp;
    px += fx * speed * dt;
    py += fy * speed * dt;
    pz += fz * speed * dt;
    px = fminf(fmaxf(px, low_x), high_x);
    pz = fminf(fmaxf(pz, low_z), high_z);
    py = fminf(py, ceiling);

    // the ground, and in the first mission the walls of the trench
    float floor = ground(px, pz);
    if (!world) {
        int column = (int)((px - origin_x) / cell), row = (int)((pz - origin_z) / cell);
        floor = is_trench(column, row) && fabsf(pz) < TRENCH_HALF + 6 ? TRENCH_FLOOR + 5 : 5;
        if (py < 0 && fabsf(pz) > TRENCH_HALF && floor < 0) {
            pz = pz > 0 ? TRENCH_HALF : -TRENCH_HALF;
            hurt(20 * dt);
        }
    }
    if (py < floor) {
        hurt((floor - py) * 2);
        py = floor;
        ppitch = fminf(ppitch, -0.05f);
    }

    cooldown -= dt;
    if (fire && cooldown <= 0 && !ending) {
        cooldown = 0.18f;
        float tx = px + fx * 400, ty = py + fy * 400, tz = pz + fz * 400;
        // a little help with the aim: the closest target near the crosshair
        float best = 0.985f;
        for (int i = 0; i < thing_count; i++) {
            const Thing& t = things[i];
            if (t.hp <= 0 || t.kind == BARRIER || t.kind == PORT || t.kind == FLIGHT || t.kind == GROUP || ally(t)) continue;
            float dx = t.x - px, dy = t.y + (t.kind == TOWER ? 70 : t.kind == TURRET ? 18 : 0) - py,
                  dz = t.z - pz, d = sqrtf(dx * dx + dy * dy + dz * dz);
            float along = (dx * fx + dy * fy + dz * fz) / (d + 0.01f);
            if (d < 550 && along > best) best = along, tx = px + dx, ty = py + dy, tz = pz + dz;
        }
        sound(SND_LASER, 0.6f);
        for (int side = -1; side <= 1; side += 2) {
            float wx = px - cosf(pyaw) * 5 * side, wz = pz + sinf(pyaw) * 5 * side;
            shoot(wx, py, wz, tx, ty, tz, 600, true);
        }
    }
    if (torpedo && torpedo_life <= 0 && !world && phase == 2 && !ending) {
        torpedo_x = px, torpedo_y = py - 2, torpedo_z = pz;
        torpedo_life = 2.5f;
        sound(SND_TORPEDO);
    }

    for (int i = 0; i < thing_count; i++) {
        Thing& t = things[i];
        if (t.hp <= 0 || t.kind == FLIGHT || t.kind == GROUP) continue;
        float dx = px - t.x, dy = py - t.y, dz = pz - t.z;
        float flat = sqrtf(dx * dx + dz * dz), d = sqrtf(flat * flat + dy * dy);
        t.wait -= dt;
        if (t.kind == TURRET || t.kind == TOWER || t.kind == SHOOTER) {
            float muzzle = t.kind == TOWER ? 130 : t.kind == SHOOTER ? bulk(t) : 30;
            if (t.wait <= 0 && d < 480 && !ending) {
                t.wait = 1.6f + (rand() % 100) / 80.0f;
                t.yaw = atan2f(dx, dz);
                float miss = d * 0.04f;
                shoot(t.x, t.y + muzzle, t.z, px + (rand() % 100 - 50) * miss / 50, py,
                      pz + (rand() % 100 - 50) * miss / 50, 240, false);
                sound(SND_ENEMY, heard(t.x, t.y, t.z) * 0.7f);
            }
            if (t.kind == TOWER && flat < 24 && py < 140) {
                hurt(30);
                px = t.x + dx / (flat + 0.01f) * 26;
                pz = t.z + dz / (flat + 0.01f) * 26;
            }
        } else if (t.kind == BARRIER) {
            if (fabsf(dx) < 19 && fabsf(dy) < 25 && fabsf(dz) < 29) {
                hurt(35);
                py = t.y + 27;
            }
        } else if (t.kind == TIE && t.path >= 0) {
            // flies its path; an open one waits for the player
            const Spline& path = paths[t.path];
            const bool loop = path.closed();
            t.moving |= loop || d < 900;
            if (!t.moving) continue;
            // on a circuit: breaks off to attack a player who comes close, once
            // it is where the free flight below would not have to move it
            if (loop && d < 500 && t.y > ground(t.x, t.z) + 20 && t.y < ceiling
                    && t.x > low_x + 90 && t.x < high_x - 90 && t.z > low_z + 120 && t.z < high_z - 120) {
                t.path = -1;
                t.wait = 0;
                continue;
            }
            if (!fly(t, 75, dt)) {
                t.path = -1;  // at its end: on its own
                continue;
            }
            if (d < 400 && fabsf(wrap(atan2f(dx, dz) - t.yaw)) < 0.5f && rand() % 100 < 2 && !ending) {
                shoot(t.x, t.y, t.z, px, py, pz, 260, false);
                sound(SND_ENEMY, heard(t.x, t.y, t.z));
            } else if (world && rand() % 100 < 2) {
                if (const Thing* a = near_ally(t, 300)) shoot(t.x, t.y, t.z, a->x, a->y, a->z, 260, false);
            }
            if (d < 70 && flyby_wait <= 0) sound(SND_FLYBY), flyby_wait = 1.5f;
        } else if (t.kind == CRAFT) {
            // allies and Vader's flight keep to their paths until the level takes them off
            const bool loop = paths[t.path].closed();
            t.moving |= loop || d < 900;
            if (!t.moving) continue;
            float velocity = ally(t) ? 90 : 75;
            if (t.craft == VADER && px > t.x + 60) velocity = speed;  // he stays on your tail
            if (!fly(t, velocity, dt)) {
                t.hp = 0;
                if (routes[t.path].blows) {
                    explode(t.x, t.y, t.z, 16, 1.5f);
                    sound(SND_EXPLOSION, fmaxf(heard(t.x, t.y, t.z), 0.3f));
                }
                continue;
            }
            if (ally(t)) {
                if (rand() % 100 < 3)
                    for (int k = 0; k < thing_count; k++) {
                        const Thing& foe = things[k];
                        const float fx = foe.x - t.x, fy = foe.y - t.y, fz = foe.z - t.z;
                        const float r = sqrtf(fx * fx + fy * fy + fz * fz);
                        if (foe.kind != TIE || foe.hp <= 0 || r > 350) continue;
                        if (fx * sinf(t.yaw) + fz * cosf(t.yaw) < r * 0.9f) continue;
                        shoot(t.x, t.y, t.z, foe.x, foe.y, foe.z, 500, true, true);
                        break;
                    }
            } else if (d < 400 && fabsf(wrap(atan2f(dx, dz) - t.yaw)) < 0.4f && rand() % 100 < 3 && !ending) {
                shoot(t.x, t.y, t.z, px, py, pz, 260, false);
                sound(SND_ENEMY, heard(t.x, t.y, t.z));
            }
        } else if (t.kind == TIE) {
            // runs at the player, breaks away when close, comes round again
            float aim = atan2f(dx, dz);
            if (d < 90) t.wait = 2.5f;
            bool breaking = t.wait > 0;
            if (d > 900) {  // holds its station, circling, until the player comes
                t.yaw = wrap(t.yaw + 0.5f * dt);
                t.x += sinf(t.yaw) * 40 * dt;
                t.z += cosf(t.yaw) * 40 * dt;
                continue;
            }
            t.yaw = approach(t.yaw, breaking ? aim + PI : aim, 0.9f * dt);
            float want_pitch = breaking ? -0.3f : atan2f(t.y - py, flat);
            t.pitch = approach(t.pitch, want_pitch, 0.8f * dt);
            t.x += sinf(t.yaw) * cosf(t.pitch) * 75 * dt;
            t.y = fminf(fmaxf(t.y - sinf(t.pitch) * 75 * dt, world ? ground(t.x, t.z) + 20 : 25.0f),
                        world ? ceiling : 400.0f);
            t.z += cosf(t.yaw) * cosf(t.pitch) * 75 * dt;
            // inside the map, or the player, who cannot leave it, never gets there
            t.x = fminf(fmaxf(t.x, low_x + 90), high_x - 90);
            t.z = fminf(fmaxf(t.z, low_z + 120), high_z - 120);
            if (!breaking && d < 400 && fabsf(wrap(aim - t.yaw)) < 0.15f && rand() % 100 < 4 && !ending) {
                shoot(t.x, t.y, t.z, px, py, pz, 260, false);
                sound(SND_ENEMY, heard(t.x, t.y, t.z));
            } else if (world && !breaking && rand() % 100 < 2) {
                if (const Thing* a = near_ally(t, 300)) shoot(t.x, t.y, t.z, a->x, a->y, a->z, 260, false);
            }
            if (d < 70 && flyby_wait <= 0) sound(SND_FLYBY), flyby_wait = 1.5f;
        }
    }

    for (Bolt& b : bolts) {
        if (b.life <= 0) continue;
        b.life -= dt;
        float ox = b.x, oy = b.y, oz = b.z;
        b.x += b.vx * dt;
        b.y += b.vy * dt;
        b.z += b.vz * dt;
        if (b.harmless) continue;
        // distance from a point to this step of the bolt
        auto near = [&](float x, float y, float z, float r) {
            float sx = b.x - ox, sy = b.y - oy, sz = b.z - oz;
            float k = ((x - ox) * sx + (y - oy) * sy + (z - oz) * sz) / (sx * sx + sy * sy + sz * sz + 0.001f);
            k = fminf(fmaxf(k, 0), 1);
            float ex = ox + sx * k - x, ey = oy + sy * k - y, ez = oz + sz * k - z;
            return ex * ex + ey * ey + ez * ez < r * r;
        };
        if (!b.ours) {
            if (near(px, py, pz, 6)) {
                b.life = 0;
                hurt(6);
                continue;
            }
            for (int i = 0; i < thing_count; i++) {  // or an ally
                Thing& a = things[i];
                if (a.kind != CRAFT || !ally(a) || a.hp <= 0 || !near(a.x, a.y, a.z, bulk(a))) continue;
                b.life = 0;
                explode(b.x, b.y, b.z, 3, 0.4f);
                if (--a.hp == 0) {
                    explode(a.x, a.y, a.z, fmaxf(bulk(a) * 1.3f, 13.0f), 1.2f);
                    sound(SND_EXPLOSION, 0.35f + 0.65f * fmaxf(heard(a.x, a.y, a.z), 0));
                    if (a.flight >= 0) {
                        script.event(UNIT_OF + a.flight);
                        if (--things[a.flight].hp == 0) script.event(a.flight);
                    }
                }
                break;
            }
            continue;
        }
        for (int i = 0; i < thing_count && b.life > 0; i++) {
            Thing& t = things[i];
            if (t.hp <= 0 || t.kind == PORT || t.kind == FLIGHT || t.kind == GROUP || ally(t)) continue;
            bool hit;
            if (t.kind == TOWER) hit = b.y < 145 && near(t.x, fminf(fmaxf(b.y, 5.0f), 135.0f), t.z, 24);
            else if (t.kind == TURRET) hit = near(t.x, t.y + 18, t.z, 14);
            else if (t.kind == TIE || t.kind == CRAFT) hit = near(t.x, t.y, t.z, bulk(t));
            else if (t.kind == TARGET || t.kind == SHOOTER) hit = near(t.x, t.y + bulk(t) * 0.5f, t.z, bulk(t));
            else hit = near(t.x, t.y, t.z, 18);
            if (!hit) continue;
            b.life = 0;
            explode(b.x, b.y, b.z, 3, 0.4f);  // where the bolt struck
            if (t.kind == BARRIER || (t.kind == CRAFT && t.craft == VADER)) break;  // he gets away
            if (--t.hp == 0) {
                const float size = t.kind == TOWER ? 45 : t.kind == TURRET ? 18 : fmaxf(bulk(t) * 1.3f, 13.0f);
                const float top = t.kind == TOWER ? 90 : t.kind == TURRET ? 14 : 0;
                explode(t.x, t.y + top, t.z, size, t.kind == TOWER ? 2 : 1.2f);
                sound(t.kind == TOWER ? SND_BLAST : SND_EXPLOSION, 0.35f + 0.65f * fmaxf(heard(t.x, t.y, t.z), 0));
                if (t.kind != CRAFT) kills++;
                if (t.kind != TIE && t.kind != CRAFT) {
                    script.event(i);
                } else if (t.flight >= 0) {
                    script.event(UNIT_OF + t.flight);
                    if (--things[t.flight].hp == 0) script.event(t.flight);
                }
            }
        }
    }

    if (torpedo_life > 0) {
        torpedo_life -= dt;
        const Thing* port = objective();
        float dx = port ? port->x - torpedo_x : 1e6f;
        if (port && dx < 380 && dx > -20) {  // locked on: it dives into the port
            float dy = port->y - torpedo_y, dz = port->z - torpedo_z, d = sqrtf(dx * dx + dy * dy + dz * dz);
            if (d < 12) {
                torpedo_life = 0;
                script.set_bit(PORT_BIT);
                explode(port->x, port->y + 20, port->z, 70, 2.5f);
                sound(SND_BLAST);
            } else {
                torpedo_x += dx / d * 320 * dt;
                torpedo_y += dy / d * 320 * dt;
                torpedo_z += dz / d * 320 * dt;
            }
        } else {
            torpedo_x += 320 * dt;
        }
    }
    if (!world && phase == 2 && !ending) {
        const Thing* port = objective();
        if (port && px > port->x + 150 && torpedo_life <= 0) {
            // back to the last of the level's restart points before the port
            float from = port->x - 2500;
            for (int i = 0; i < thing_count; i++)
                if (things[i].kind == RESTART && things[i].x < port->x - 1000) from = fmaxf(from, things[i].x);
            px = from;
            banner("FALLASTE - OTRA PASADA", 3);
        }
    }

    hit_wait -= dt;
    flyby_wait -= dt;
    for (Blast& b : blasts)
        if (b.age < b.life) b.age += dt;
    follow_flights();
    const uint64_t s0 = timer_us_gettime64();
    script.update(dt);
    profile[1] += timer_us_gettime64() - s0;
    start_flights();
    if (world && !by_script && !ending && goal && kills >= goal) {
        ending = 2;
        banner("NIVEL COMPLETADO - Y: NIVELES", 1e9f);
        printf("red_two_dc: level won, %d kills\n", kills);
    }
    if (!ending && script.result) {
        ending = script.result < 0 ? -1 : world || phase == 2 ? 2 : 1;
        banner(script.result < 0 ? "MISION FALLIDA - START REINTENTA"
                   : world ? "NIVEL COMPLETADO - Y: NIVELES" : phase == 2 ? "MISION CUMPLIDA" : "OBJETIVO CUMPLIDO",
               ending == 1 ? 4 : 1e9f);
        printf("red_two_dc: phase %d %s\n", phase + 1, script.result > 0 ? "won" : "lost");
        if (script.ended_by) {
            const uint8_t* r = script.ended_by->code;
            printf("red_two_dc: rule of %u: %02x%02x%02x%02x %02x%02x%02x%02x %02x%02x%02x%02x %02x%02x%02x%02x\n",
                   (unsigned)script.ended_by->owner, r[0], r[1], r[2], r[3], r[8], r[9], r[10], r[11], r[12], r[13],
                   r[14], r[15], r[16], r[17], r[18], r[19]);
        }
    }
}

static void draw_blasts(void) {
    for (const Blast& b : blasts) {
        if (b.age >= b.life) continue;
        const pvr_poly_hdr_t* hdr = explosion_frame((int)(b.age / b.life * EXPLOSION_FRAMES));
        float c[3];
        to_camera(b.x - cam_x, b.y - cam_y, b.z - cam_z, c);
        if (!hdr || c[2] < NEAR_Z + 4 || !visible(c, b.size)) continue;
        const float inv = 1 / c[2], half = fminf(FOCAL * b.size * inv, 400.0f);
        const float x = 320 + FOCAL * c[0] * inv, y = 240 - FOCAL * c[1] * inv;
        pvr_prim(hdr, sizeof(*hdr));
        emit(x - half, y + half, inv, 0, 1, 0xFFFFFFFF, false);
        emit(x - half, y - half, inv, 0, 0, 0xFFFFFFFF, false);
        emit(x + half, y + half, inv, 1, 1, 0xFFFFFFFF, false);
        emit(x + half, y - half, inv, 1, 0, 0xFFFFFFFF, true);
        triangles += 2;
    }
}

// ---------------------------------------------------------------- frame

// The enemies, allies and the objective around the ship, seen from above with the nose up.
static void radar(float x0, float y0, float range) {
    const float cx = x0 + 92, cy = y0 + 42, rx = 62, ry = 40;  // the game's ring is an ellipse: a disc seen at a slant
    ui_box(cx - rx - 8, cy - ry - 6, cx + rx + 8, cy + ry + 10, 0x60000000);  // the game's panel is a map of some level
    ui_sprite(SP_RADAR_ARC, x0, y0, 184, 104, 0xFFFFFFFF);
    const float sy = sinf(pyaw), cy_ = cosf(pyaw), k = 1 / range;
    const Thing* goal_thing = objective();
    for (int i = 0; i < thing_count; i++) {
        const Thing& t = things[i];
        if (t.hp <= 0 || t.kind == START || t.kind == FLIGHT || t.kind == GROUP || t.kind == PACE
                || t.kind == LEAVE || t.kind == RESTART || t.kind == BARRIER)
            continue;
        const float dx = t.x - px, dz = t.z - pz;
        float r = (dz * sy - dx * cy_) * k, a = (dx * sy + dz * cy_) * k;
        const float d = sqrtf(r * r + a * a);
        if (d > 1) r /= d, a /= d;  // beyond the range: on the ring
        uint32_t color = 0xFFFF4030;
        float size = 1.5f;
        if (ally(t)) color = 0xFF40A0FF;
        else if (t.kind == TURRET || t.kind == TOWER || t.kind == TARGET || t.kind == SHOOTER || t.kind == PORT)
            color = 0xFFC08030, size = 2;
        if (&t == goal_thing) color = 0xFFFFE040, size = 3;
        ui_box(cx + r * rx - size, cy - a * ry - size, cx + r * rx + size, cy - a * ry + size, color);
    }
}

static void bar(float x, float y, float w, float h, float fraction, uint32_t color) {
    fraction = fminf(fmaxf(fraction, 0), 1);
    ui_box(x - 2, y - 2, x + w + 2, y + h + 2, 0xB0102028);
    ui_box(x, y, x + w * fraction, y + h, color);
}

static void hud_panels(void) {
    const bool art = ui_have_art();
    if (art) {
        // shields in the ring of the game, speed and height beside it
        const uint32_t tint = health > 35 ? 0xFFFFFFFF : 0xFFFF6050;
        ui_sprite(SP_RING, 20, 388, 72, 72, tint);
        const int shield = (int)health;
        ui_digits(56 - ui_digits_width(22, shield, 1) / 2, 412, 22, 0xFFFFFFFF, shield, 1);
        ui_digits(104, 404, 26, 0xFFE0F0FF, (int)speed, 1);
        ui_game_text(104 + ui_digits_width(26, (int)speed, 1) + 6, 410, 0xFFB0C8E0, 0.6f, "VEL");
        ui_digits(104, 436, 18, 0xFFC8F4C8, (int)(py - ground(px, pz)), 1);
        ui_game_text(104 + ui_digits_width(18, (int)(py - ground(px, pz)), 1) + 6, 436, 0xFFA0C0A0, 0.6f, "ALT");
    } else {
        ui_game_text(30, 28, 0xFFB0E0FF, 0.6f, "ESCUDOS %d%%", (int)health);
        bar(30, 46, 180, 10, health / 100, health > 35 ? 0xFF40C0FF : 0xFFFF4030);
        ui_game_text(30, 404, 0xFFB0E0FF, 0.6f, "VEL %d  ALT %d", (int)speed, (int)(py - ground(px, pz)));
        bar(30, 424, 180, 8, (speed - 45) / 125, 0xFF80E080);
    }
    // what is left to do, top centre
    char goal_line[48] = "";
    if (world && by_script) snprintf(goal_line, sizeof(goal_line), "CUMPLE LOS OBJETIVOS");
    else if (world) snprintf(goal_line, sizeof(goal_line), "ENEMIGOS %d / %d", kills < goal ? kills : goal, goal);
    else if (phase == 0) snprintf(goal_line, sizeof(goal_line), "TORRES %d", (int)(script.vars[13] - script.vars[11]));
    else if (phase == 1) snprintf(goal_line, sizeof(goal_line), "CAZAS %d", (int)(6 - script.vars[23]));
    else snprintf(goal_line, sizeof(goal_line), "TORPEDO %s", torpedo_life > 0 ? "EN VUELO" : "LISTO (X)");
    ui_game_text(320 - ui_game_width(0.7f, goal_line) / 2, 26, 0xFFFFD060, 0.7f, "%s", goal_line);
    int friends = 0, foes = 0;
    for (int i = 0; i < thing_count; i++) {
        const Thing& t = things[i];
        friends += t.hp > 0 && ally(t);
        foes += t.hp > 0 && (t.kind == TIE || t.kind == TARGET || t.kind == SHOOTER);
    }
    if (art) {
        ui_game_text(30, 22, 0xFF60B0FF, 0.6f, "ALIADOS");
        ui_digits(30, 40, 28, 0xFF60B0FF, friends, 1);
        ui_game_text(640 - 30 - ui_game_width(0.6f, "ENEMIGOS"), 22, 0xFFFF8070, 0.6f, "ENEMIGOS");
        ui_digits(640 - 30 - ui_digits_width(28, foes, 1), 40, 28, 0xFFFF8070, foes, 1);
        radar(446, 366, world ? 1600.0f : 1200.0f);
    } else {
        if (friends) ui_game_text(30, 66, 0xFF60B0FF, 0.6f, "ALIADOS %d", friends);
        ui_game_text(520, 28, 0xFFFF8070, 0.6f, "ENEMIGOS %d", foes);
    }
}

// What a developer wants to see while it runs: the Carmageddon port's meter, for this game.
static void debug_overlay(void) {
    static uint64_t window, update_us, script_us, ground_us, scene_us, hud_us;
    static unsigned frames, shown_ram, shown_vram, shown_ms[5];
    static char rows[8][40];
    static uint64_t text_at;
    const uint64_t now = timer_us_gettime64();
    if (!window) window = now;
    frames++;
    if (now - window >= 1000000) {
        const uint64_t elapsed = now - window;
        shot_fps = (unsigned)((frames * 1000000ull + elapsed / 2) / elapsed);
        shot_cpu = waited_us < elapsed ? (unsigned)((elapsed - waited_us) * 100 / elapsed) : 0;
        shown_ms[0] = (unsigned)(profile[0] / 100 / frames);
        shown_ms[1] = (unsigned)(profile[1] / 100 / frames);
        shown_ms[2] = (unsigned)(profile[2] / 100 / frames);
        shown_ms[3] = (unsigned)(profile[3] / 100 / frames);
        shown_ms[4] = (unsigned)(profile[4] / 100 / frames);
        memset(profile, 0, sizeof(profile));
        waited_us = 0;
        frames = 0;
        window = now;
    }
    if (!text_at || now - text_at >= 250000) {
        text_at = now;
        shown_ram = (unsigned)(_arch_mem_top - 0x10000 - (uintptr_t)sbrk(0)) + (unsigned)mallinfo().fordblks;
        shown_vram = (unsigned)pvr_mem_available();
        int awake = 0, friends = 0;
        for (int i = 0; i < thing_count; i++) {
            awake += things[i].hp > 0 && (things[i].kind == TIE || things[i].kind == TARGET || things[i].kind == SHOOTER);
            friends += things[i].hp > 0 && ally(things[i]);
        }
#define MS(k) shown_ms[k] / 10, shown_ms[k] % 10
        snprintf(rows[0], sizeof(rows[0]), "FPS %u CPU %u%% TRI %u", shot_fps, shot_cpu, triangles);
        snprintf(rows[1], sizeof(rows[1]), "RAM %uK VRAM %uK", shown_ram / 1024, shown_vram / 1024);
        snprintf(rows[2], sizeof(rows[2]), "POS %d %d %d RUM %d", (int)px, (int)py, (int)pz, (int)(pyaw * 57.3f));
        snprintf(rows[3], sizeof(rows[3]), "UPD %u.%u SCR %u.%u SUE %u.%u", MS(0), MS(1), MS(2));
        snprintf(rows[4], sizeof(rows[4]), "ESC %u.%u HUD %u.%u MS", MS(3), MS(4));
        snprintf(rows[5], sizeof(rows[5]), "OBJ %d ENE %d ALI %d MUE %d", thing_count, awake, friends, kills);
        snprintf(rows[6], sizeof(rows[6]), "REGLAS %d/%d V1 %d V2 %d", script.live(), script.count,
                 (int)script.vars[1], (int)script.vars[2]);
        snprintf(rows[7], sizeof(rows[7]), "%s F%d %s", strrchr(level_path ? level_path : "/mision", '/') + 1,
                 phase + 1, ending == 2 ? "GANADO" : ending == -1 ? "PERDIDO" : by_script ? "GUION" : "MUERTES");
#undef MS
    }
    ui_box(386, 78, 636, 78 + 8 * 15 + 6, 0xA0000000);
    for (int i = 0; i < 8; i++) ui_text(391, 81 + i * 15, i == 7 && ending == -1 ? 0xFFFF6060 : 0xFFE0FFE0, 0.6f, "%s", rows[i]);
}

static void hud(void) {
    pvr_prim(&hud_hdr, sizeof(hud_hdr));
    const float inv = 10.0f;
    const bool art = ui_have_art();  // the game's sprites go in the 2D layer below
    float cross_x = 0, cross_y = 0, mark_x = 0, mark_y = 0;
    int cross = 0, mark = 0;  // mark: 1 a lock box, 2 an arrow at the edge
    // crosshair, 60 m ahead of the ship
    float c[3], cp = cosf(ppitch);
    to_camera(px + sinf(pyaw) * cp * 90 - cam_x, py - sinf(ppitch) * 90 - cam_y,
              pz + cosf(pyaw) * cp * 90 - cam_z, c);
    if (c[2] > NEAR_Z) {
        float x = 320 + FOCAL * c[0] / c[2], y = 240 - FOCAL * c[1] / c[2];
        if (art) {
            cross = 1, cross_x = x, cross_y = y;
        } else {
            quad(x - 14, y - 1, x - 5, y + 1, inv, 0xFF60FF80);
            quad(x + 5, y - 1, x + 14, y + 1, inv, 0xFF60FF80);
            quad(x - 1, y - 14, x + 1, y - 5, inv, 0xFF60FF80);
            quad(x - 1, y + 5, x + 1, y + 14, inv, 0xFF60FF80);
        }
    }
    // the objective: a box on it, or a mark on the edge of the screen toward it
    const Thing* t = objective();
    if (t) {
        float o[3];
        to_camera(t->x - cam_x, t->y + (t->kind == TOWER ? 70 : 0) - cam_y, t->z - cam_z, o);
        float x = 320 + FOCAL * o[0] / fmaxf(o[2], 1.0f), y = 240 - FOCAL * o[1] / fmaxf(o[2], 1.0f);
        if (art) {
            const bool on = o[2] > 1 && x > 20 && x < 620 && y > 20 && y < 460;
            if (!on) {
                const float n = sqrtf(o[0] * o[0] + o[1] * o[1]) + 0.01f;
                x = 320 + o[0] / n * 200;
                y = 240 - o[1] / n * 200;
            }
            mark = on ? 1 : 2, mark_x = x, mark_y = y;
        } else if (o[2] > 1 && x > 20 && x < 620 && y > 20 && y < 460) {
            quad(x - 12, y - 12, x + 12, y - 10, inv, 0xFFFFC020);
            quad(x - 12, y + 10, x + 12, y + 12, inv, 0xFFFFC020);
            quad(x - 12, y - 10, x - 10, y + 10, inv, 0xFFFFC020);
            quad(x + 10, y - 10, x + 12, y + 10, inv, 0xFFFFC020);
        } else {
            float n = sqrtf(o[0] * o[0] + o[1] * o[1]) + 0.01f;
            x = 320 + o[0] / n * 200;
            y = 240 - o[1] / n * 200;
            quad(x - 7, y - 7, x + 7, y + 7, inv, 0xFFFFC020);
        }
    }
    // from here the 2D layer is text and boxes
    ui_begin(true);
    triangles += 4;
    if (cross) ui_sprite(SP_CROSS, cross_x - 32, cross_y - 24, 64, 48, 0xFF60FF80);
    if (mark == 1) ui_sprite(SP_LOCK_L, mark_x - 33, mark_y - 33, 66, 66, 0xFFFFC020);
    if (mark == 2) ui_sprite(SP_MARK, mark_x - 12, mark_y - 12, 24, 24, 0xFFFFC020);
    hud_panels();
    if (banner_time > 0) ui_game_text(320 - ui_game_width(1, banner_text) / 2, 64, 0xFFFFE070, 1, "%s", banner_text);
    if (paused) {
        const char* line = "PAUSA   START: SEGUIR   Y: MENU";
        ui_box(120, 190, 520, 250, 0xA0000000);
        ui_game_text(320 - ui_game_width(0.8f, line) / 2, 208, 0xFFFFFFFF, 0.8f, "%s", line);
    }
    if (debug_on) debug_overlay();
}

bool game_start(const char* path, int first_phase, bool autoplay, const char* label) {
    loading_label = label;
    pvr_poly_cxt_t cxt;
    pvr_poly_cxt_col(&cxt, PVR_LIST_OP_POLY);
    cxt.gen.culling = PVR_CULLING_NONE;
    pvr_poly_compile(&flat_hdr, &cxt);
    pvr_poly_cxt_col(&cxt, PVR_LIST_TR_POLY);
    cxt.gen.culling = PVR_CULLING_NONE;
    pvr_poly_compile(&hud_hdr, &cxt);
    effects_init();
    demo = autoplay;
    paused = false;
    level_path = path;
    world = path != nullptr;
    return load_phase(world ? 0 : first_phase);
}

void game_waited(uint64_t us) { waited_us += us; }
void game_set_debug(bool on) { debug_on = on; }
bool game_debug(void) { return debug_on; }

bool game_may_leave(void) { return paused || ending == -1 || ending == 2; }

unsigned game_frame(const cont_state_t* pad, uint32_t pressed, float dt) {
    if (pressed & CONT_START) {
        if (ending == -1) load_phase(phase);
        else if (ending == 2) load_phase(0);
        else paused = !paused;
    }
    if (pad && pad->ltrig > 20 && pad->rtrig > 20 && (pressed & CONT_B)) debug_on = !debug_on;
    const uint64_t u0 = timer_us_gettime64();
    if (!paused) {
        update(pad, pressed, dt);
        if (banner_time > 0) banner_time -= dt;
        if (ending == 1 && banner_time <= 0) load_phase(phase + 1);
        // the demo goes round the mission, or the level
        static float rest;
        rest = demo && ending == 2 ? rest + dt : 0;
        if (rest > 6) load_phase(0);
    }
    if (!file) return 0;
    const uint64_t u1 = timer_us_gettime64();
    profile[0] += u1 - u0;
    engine(!paused && ending != -1);

    cam_sp = sinf(ppitch * 0.8f + 0.06f);
    cam_cp = cosf(ppitch * 0.8f + 0.06f);
    cam_sy = sinf(pyaw);
    cam_cy = cosf(pyaw);
    cam_x = px - cam_sy * cosf(ppitch) * 22;
    cam_z = pz - cam_cy * cosf(ppitch) * 22;
    cam_y = py + sinf(ppitch) * 22 + 5;
    triangles = 0;

    const uint64_t t0 = timer_us_gettime64();
    pvr_list_begin(PVR_LIST_OP_POLY);
    if (relief)
        triangles += terrain_draw(cam_x, cam_y, cam_z, pyaw, ppitch * 0.8f + 0.06f);
    else
        stars();
    if (world && models[WORLD_SKY].count) draw(WORLD_SKY, cam_x, cam_y, cam_z, 0, 0, 0);
    const uint64_t t1 = timer_us_gettime64();
    int column = (int)((cam_x - origin_x) / cell), row = (int)((cam_z - origin_z) / cell);
    int reach = (int)(FAR_Z / cell) + 1;
    for (int r = row - reach; r <= row + reach; r++)
        for (int c = column - reach; c <= column + reach; c++) {
            if (r < 0 || r >= grid_d || c < 0 || c >= grid_w) continue;
            uint8_t tile = tiles[r * grid_w + c];
            if (!models[tile & (TILES - 1)].count) continue;
            float x = origin_x + (c + 0.5f) * cell, z = origin_z + (r + 0.5f) * cell;
            float d = sqrtf((x - cam_x) * (x - cam_x) + (z - cam_z) * (z - cam_z));
            int id = (tile & (TILES - 1)) + (d < NEAR_TILE || !models[TILES + (tile & (TILES - 1))].count ? 0 : TILES);
            draw(id, x, 0, z, (tile >> 6) * PI / 2, 0, 0);
        }
    for (int i = 0; i < thing_count; i++) {
        const Thing& t = things[i];
        float d = (t.x - cam_x) * (t.x - cam_x) + (t.z - cam_z) * (t.z - cam_z);
        if (t.hp <= 0 || t.kind == START || t.kind == FLIGHT || t.kind == GROUP) continue;
        if (world) {
            if (t.model) draw_far(t.model, t.x, t.y, t.z, t.yaw, t.pitch, d, far_z);
            continue;
        }
        if (t.kind == TURRET && d < 550 * 550) draw(M_TURRET, t.x, t.y, t.z, t.yaw, 0, 0);
        else if (t.kind == TOWER) draw(M_TOWER, t.x, t.y, t.z, t.yaw, 0, 0);
        else if (t.kind == BARRIER && d < 900 * 900) draw(M_BARRIER, t.x, t.y, t.z, t.yaw, 0, 0);
        else if (t.kind == PORT) draw(M_PORT, t.x, t.y + 0.5f, t.z, t.yaw, 0, 0);
        else if (t.kind == TIE && d < 700 * 700)
            draw(d < 60 * 60 ? M_TIE : d < 180 * 180 ? M_TIE_MID : M_TIE_FAR, t.x, t.y, t.z, t.yaw, t.pitch, 0);
        else if (t.kind == CRAFT && d < 700 * 700) {
            const int far = d < 60 * 60 ? 0 : d < 180 * 180 ? 1 : 2;
            static const int look[5][3] = {{M_SHIP, M_XWING_MID, M_XWING_FAR},
                                           {M_YWING, M_YWING, M_YWING_FAR},
                                           {M_FALCON, M_FALCON, M_FALCON},
                                           {M_VADER, M_VADER, M_VADER},
                                           {M_TIE, M_TIE_MID, M_TIE_FAR}};
            draw(look[t.craft][far], t.x, t.y, t.z, t.yaw, t.pitch, 0);
        }
    }
    if (ending != -1) draw(ship_model, px, py, pz, pyaw, ppitch, -roll);
    // the near scenery first: past the budget the rest of the frame goes without
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < scenery_count && triangles < 9000; i++) {
            const Piece& s = scenery[i];
            const float d = (s.x - cam_x) * (s.x - cam_x) + (s.z - cam_z) * (s.z - cam_z);
            const float reach = fminf(fmaxf(models[s.model].radius * 15, 400.0f), far_z);
            if (d < reach * reach && (d < 200 * 200) == !pass) draw_far(s.model, s.x, s.y, s.z, s.yaw, 0, d, far_z);
        }
    const uint64_t t2 = timer_us_gettime64();
    pvr_prim(&flat_hdr, sizeof(flat_hdr));
    for (const Bolt& b : bolts)
        if (b.life > 0) draw_bolt(b);
    if (torpedo_life > 0) draw_bolt({torpedo_x, torpedo_y, torpedo_z, 200, 0, 0, 1, true});
    pvr_list_finish();

    const uint64_t h0 = timer_us_gettime64();
    pvr_list_begin(PVR_LIST_TR_POLY);
    draw_blasts();
    hud();
    pvr_list_finish();
    profile[2] += t1 - t0;
    profile[3] += t2 - t1;
    profile[4] += timer_us_gettime64() - h0;
    if (world) {  // a line every 5 s: what the level is doing and where the frame goes
        static float clock;
        static uint64_t ground_us, scene_us;
        static int frames;
        ground_us += t1 - t0, scene_us += t2 - t1, frames++;
        clock += dt;
        if (clock >= 5) {
            int awake = 0;
            for (int i = 0; i < thing_count; i++)
                awake += things[i].hp > 0 && (things[i].kind == TIE || things[i].kind == TARGET || things[i].kind == SHOOTER);
            printf("red_two_dc: state kills %d, enemies up %d, ground %d us, scene %d us, v1 %d v2 %d\n", kills, awake,
                   (int)(ground_us / frames), (int)(scene_us / frames), (int)script.vars[1], (int)script.vars[2]);
            clock = 0, ground_us = scene_us = 0, frames = 0;
        }
    }
    return triangles;
}
