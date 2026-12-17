// Red Two Dreamcast. Boots into the level selector: up and down pick, left and
// right jump a page, A or START goes. Flying: stick, A fires, X torpedo,
// triggers boost and brake, START pauses, Y back to the selector when paused or
// over. Craft viewer: stick turns, triggers zoom, d-pad changes ship, Y back.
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
    {"VISOR DE NAVES", "", 0},
};
#define ENTRIES (int)(sizeof(entries) / sizeof(entries[0]))

enum Mode { SPLASH, TITLE, MENU, OPTIONS, MISSION, VIEWER };  // TITLE is the main menu

struct Vertex {  // as written by pack.py
    float x, y, z, u, v;
    uint32_t argb, end;
};

#define MAX_BATCHES 32

struct Batch {
    pvr_poly_hdr_t hdr;
    const Vertex* verts;  // inside Ship::file
    uint32_t count;
};

struct Ship {
    uint8_t* file;
    float radius;
    int batch_count, texture_count;
    Batch batches[MAX_BATCHES];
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
    if (memcmp(head.magic, "R2M2", 4) || head.textures > MAX_BATCHES || head.batches > MAX_BATCHES)
        return false;
    ship->radius = head.radius;

    uint16_t sizes[MAX_BATCHES][2];
    bool vq[MAX_BATCHES], mips[MAX_BATCHES];  // 0x8000 in the width: VQ, a 2 KB codebook and a byte per 2x2 texels
    for (uint32_t i = 0; i < head.textures; i++) {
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
        ship->textures[ship->texture_count++] = texture;
        p += bytes;
    }
    for (uint32_t i = 0; i < head.batches; i++) {
        struct { int32_t texture; uint32_t count; } batch;
        if (end - p < (int)sizeof(batch)) return false;
        memcpy(&batch, p, sizeof(batch));
        p += sizeof(batch);
        if (batch.texture >= ship->texture_count || batch.count > (size_t)(end - p) / sizeof(Vertex))
            return false;

        pvr_poly_cxt_t cxt;
        if (batch.texture < 0)
            pvr_poly_cxt_col(&cxt, PVR_LIST_OP_POLY);
        else
            pvr_poly_cxt_txr(&cxt, PVR_LIST_OP_POLY, PVR_TXRFMT_RGB565 | PVR_TXRFMT_TWIDDLED | (vq[batch.texture] ? PVR_TXRFMT_VQ_ENABLE : 0),
                             sizes[batch.texture][0], sizes[batch.texture][1],
                             ship->textures[batch.texture], PVR_FILTER_BILINEAR);
        if (batch.texture >= 0 && mips[batch.texture]) cxt.txr.mipmap = PVR_MIPMAP_ENABLE;
        cxt.gen.culling = PVR_CULLING_NONE;
        Batch& out = ship->batches[ship->batch_count++];
        pvr_poly_compile(&out.hdr, &cxt);
        out.verts = (const Vertex*)p;
        out.count = batch.count;
        p += batch.count * sizeof(Vertex);
    }
    return true;
}

static bool load_ship(const char* name, Ship* ship) {
    char path[64];
    snprintf(path, sizeof(path), DIR_PATH "/%s", name);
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

static void put(const Pt& p, bool last, float mid_x, float mid_y, float zbase) {
    const float inv = 1.0f / p.z;
    pvr_vertex_t v = {};
    v.flags = last ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX;
    v.x = mid_x + 480.0f * p.x * inv;
    v.y = mid_y - 480.0f * p.y * inv;
    v.z = zbase + inv * 8.0f;
    v.u = p.u;
    v.v = p.v;
    v.argb = p.argb;
    pvr_prim(&v, sizeof(v));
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

static void draw_free(const Ship* ship, const float m[5], const float c[5], float mid_x, float mid_y, float zbase) {
    const float my = sinf(m[3]), mc = cosf(m[3]), cy = cosf(c[3]), sy = sinf(c[3]), cp = cosf(c[4]), sp = sinf(c[4]);
    for (int b = 0; b < ship->batch_count; b++) {
        const Batch& batch = ship->batches[b];
        pvr_prim(&batch.hdr, sizeof(batch.hdr));
        Pt w[3];
        int have = 0;
        for (uint32_t i = 0; i < batch.count; i++) {
            const Vertex& s = batch.verts[i];
            const float x = (s.x * mc + s.z * my) * m[4] + m[0] - c[0], y = s.y * m[4] + m[1] - c[1],
                        z = (s.z * mc - s.x * my) * m[4] + m[2] - c[2];
            const float x1 = x * cy - z * sy, z1 = x * sy + z * cy;
            w[0] = w[1];
            w[1] = w[2];
            w[2] = {x1, y * cp + z1 * sp, z1 * cp - y * sp, s.u, s.v, s.argb};
            if (++have >= 3) triangle(w[0], w[1], w[2], mid_x, mid_y, zbase);
            if (s.end) have = 0;
        }
    }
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
static const Ship* room_craft;  // what floats over the table (the ship selector)
static float room_craft_yaw;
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
        ui_loading(0.1f, "");
        title_art = ui_title_load(), title_tried = true;
    } else if (!picture && scene != S_ROOM && !symbol_tried) {
        ui_loading(0.1f, "");
        load_ship("rebelSymbol.r2m", &symbol), symbol_tried = true;
    } else if (!picture && scene == S_ROOM && !room_tried) {
        ui_loading(0.1f, "SALA DE BRIEFING");
        load_ship("rbrTable.r2m", &room_table);
        ui_loading(0.6f, "SALA DE BRIEFING");
        load_ship("rbrCenter.r2m", &room_center), room_tried = true;
        ui_loading(1.0f, "SALA DE BRIEFING");
    } else {
        return;
    }
    ui_loading_end();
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
            if (room_craft && room_craft->file) {
                const float craft[5] = {0, 1.0f, 0, room_craft_yaw, 0.7f / room_craft->radius};
                draw_free(room_craft, craft, camera, 470, 250, 12);
            }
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
static MenuLine mlines[260];
static int mcount;

static void load_menu(void) {
    file_t f = fs_open("/cd/menu.txt", O_RDONLY);
    if (f < 0) return;
    static char buffer[24 * 1024];
    const ssize_t size = fs_read(f, buffer, sizeof(buffer) - 1);
    fs_close(f);
    if (size <= 0) return;
    buffer[size] = 0;
    for (char* line = strtok(buffer, "\n"); line && mcount < 260; line = strtok(nullptr, "\n")) {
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
    row(x, y + 88, selected == 2, SP_COUNT, "VISOR DE NAVES");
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
    params.vertex_buf_size = 1536 * 1024;
    params.opb_overflow_count = 4;
    pvr_init(&params);
    ui_init();
    music_init();
    load_menu();
    load_anim();
    mpos("symbol", &sym_x, &sym_y, 500, 250);

    list_ships();
    for (int i = 0; i < name_count; i++)
        if (strstr(names[i], "_ha.r2m")) craft[craft_count++] = i;
    if (!craft_count)
        for (; craft_count < name_count; craft_count++) craft[craft_count] = craft_count;
    printf("red_two_dc: %d ships\n", name_count);

    static Ship ship;
    Mode mode = SPLASH, back = TITLE, want = SPLASH;  // back: where Y goes from a level; want: where the fade goes
    int current = 0, loaded = -1, selected = 0, main_item = 0, option_item = 0, splash_item = 0;
    bool autoplay = true;  // the ship flies itself until the player touches the pad
    float yaw = 0.6f, pitch = 0.5f, zoom = 2.3f;
    bool touched = false;
    uint32_t held = 0, shown = 0;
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
            ui_loading(0.3f, "MUSICA");
            music_play(song);
            ui_loading(1.0f, "MUSICA");
            ui_loading_end();
        }
        music_update();
        if (fade_dir > 0 && (fade += 0.12f) >= 1) {  // black: the next screen takes over
            fade = 1;
            fade_dir = -1;
            idle = now;
            if (mode == SPLASH) ui_title_free(), title_art = title_tried = false;
            mode = want;
            if (mode == VIEWER) touched = false, loaded = -1, drop_art();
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
            timed = 0;
            since = 0;
            last = 0;
            loaded = -1;
            if (e.path && !e.path[0]) {
                mode = VIEWER;
            } else if (game_start(e.path, e.phase, autoplay, e.label)) {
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
                if (main_item == 0) start = 0, autoplay = false, back = TITLE;
                else if (main_item == 1) want = MENU, fade_dir = 1;
                else if (main_item == 2) want = VIEWER, fade_dir = 1;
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
            if (pressed & (CONT_A | CONT_START)) start = selected, autoplay = false, back = MENU;
            else if ((pressed & CONT_B) && !tour && pick < 0 && !fade_dir) want = TITLE, fade_dir = 1;
            else if (now - idle > IDLE_SECONDS * 1000 && (tour || pick >= 0)) start = 0, autoplay = true;
            draw_menu(selected, frame);
            continue;
        }
        if ((pressed & CONT_Y) && (mode == VIEWER || game_may_leave())) {
            game_free();
            free_ship(&ship);
            mode = mode == VIEWER ? TITLE : back;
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
        if (st) {
            uint32_t tapped = st->buttons & ~shown;
            shown = st->buttons;
            int jx = abs(st->joyx) > 20 ? st->joyx : 0;
            int jy = abs(st->joyy) > 20 ? st->joyy : 0;
            if (jx || jy || st->ltrig > 20 || st->rtrig > 20
                    || (tapped & (CONT_DPAD_LEFT | CONT_DPAD_RIGHT)))
                touched = true;
            yaw += jx * 0.0004f;
            pitch += jy * 0.0004f;
            zoom += (st->ltrig - st->rtrig) * 0.00008f;
            zoom = fminf(fmaxf(zoom, 1.2f), 6.0f);
            if (tapped & CONT_DPAD_RIGHT) current = (current + 1) % craft_count;
            if (tapped & CONT_DPAD_LEFT) current = (current + craft_count - 1) % craft_count;
        }
        if (!touched) {
            yaw += 0.01f;
            current = (frame / TOUR_FRAMES) % craft_count;
        }
        preload(false, S_ROOM);
        if (current != loaded) {
            ui_loading(0.2f, craft_label(names[craft[current]]));
            bool ok = load_ship(names[craft[current]], &ship);
            ui_loading(1.0f, craft_label(names[craft[current]]));
            ui_loading_end();
            printf("red_two_dc: %s %s, %d textures, %u KB video memory free\n", names[craft[current]],
                   ok ? "loaded" : "FAILED", ship.texture_count,
                   (unsigned)(pvr_mem_available() / 1024));
            loaded = current;
            timed = 0;
            since = timer_ms_gettime64();
        }

        pvr_wait_ready();
        pvr_scene_begin();
        room_craft = ship.file ? &ship : nullptr;
        room_craft_yaw = yaw;
        backdrop(frame, false, S_ROOM);
        pvr_list_begin(PVR_LIST_TR_POLY);
        ui_begin(true);
        const char* label = craft_label(names[craft[current]]);
        ui_box(0, 400, 640, 480, 0x90050810);
        ui_game_text(320 - ui_game_width(1.0f, label) / 2, 410, 0xFFFFE070, 1.0f, "%s", label);
        ui_game_text(170, 450, 0xFF8090A0, 0.6f, "IZQ/DER: NAVE    PALANCA: GIRAR    Y: VOLVER");
        fade_quad();
        pvr_list_finish();
        pvr_scene_finish();
        room_craft = nullptr;

        // Average over a few seconds; the clock restarts after each load.
        if (++timed == TOUR_FRAMES - 1) {
            printf("red_two_dc: %s %.1f fps\n", names[craft[current]],
                   timed * 1000.0f / (float)(timer_ms_gettime64() - since));
            timed = 0;
            since = timer_ms_gettime64();
        }
    }
    free_ship(&ship);
    return 0;
}
