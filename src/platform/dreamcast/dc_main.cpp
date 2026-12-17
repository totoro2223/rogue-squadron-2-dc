// Red Two Dreamcast. Boots into the level selector: up and down pick, left and
// right jump a page, A or START goes. Flying: stick, A fires, X torpedo,
// triggers boost and brake, START pauses, Y back to the selector when paused or
// over. Craft viewer: stick turns, triggers zoom, d-pad changes ship, Y back.
// Left alone, the selector starts the first mission and it plays by itself.
// /cd/pick.txt (test discs): an entry number, or "tour" to go through them all.
#include <kos.h>
#include <malloc.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "game.h"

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

enum Mode { MENU, MISSION, VIEWER };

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

static char names[32][32];
static int name_count;

static void list_ships(void) {
    file_t dir = fs_open(DIR_PATH, O_RDONLY | O_DIR);
    if (dir < 0) return;
    const dirent_t* entry;
    while (name_count < 32 && (entry = fs_readdir(dir)))
        if (strstr(entry->name, ".r2m") || strstr(entry->name, ".R2M"))
            snprintf(names[name_count++], sizeof(names[0]), "%s", entry->name);
    fs_close(dir);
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
    for (uint32_t i = 0; i < head.textures; i++) {
        if (end - p < 4) return false;
        memcpy(sizes[i], p, 4);
        p += 4;
        size_t bytes = sizes[i][0] * sizes[i][1] * 2;
        if (!bytes || bytes > (size_t)(end - p)) return false;
        pvr_ptr_t texture = pvr_mem_malloc(bytes);
        if (!texture) return false;
        pvr_txr_load_ex(p, texture, sizes[i][0], sizes[i][1], PVR_TXRLOAD_16BPP);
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
            pvr_poly_cxt_txr(&cxt, PVR_LIST_OP_POLY, PVR_TXRFMT_RGB565 | PVR_TXRFMT_TWIDDLED,
                             sizes[batch.texture][0], sizes[batch.texture][1],
                             ship->textures[batch.texture], PVR_FILTER_BILINEAR);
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

static void draw(const Ship* ship, float yaw, float pitch, float dist) {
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
            v.x = 320.0f + focal * x * inv;
            v.y = 240.0f - focal * y * inv;
            v.z = inv;
            v.u = s.u;
            v.v = s.v;
            v.argb = s.argb;
            pvr_prim(&v, sizeof(v));
        }
    }
}

// The list, written with the BIOS font into a texture when it changes.
static void draw_menu(int selected) {
    static uint16_t pixels[512 * 512] __attribute__((aligned(32)));
    static pvr_ptr_t texture;
    static pvr_poly_hdr_t hdr;
    static int drawn = -1;
    if (!texture) {
        texture = pvr_mem_malloc(sizeof(pixels));
        pvr_poly_cxt_t cxt;
        pvr_poly_cxt_txr(&cxt, PVR_LIST_OP_POLY, PVR_TXRFMT_RGB565 | PVR_TXRFMT_NONTWIDDLED, 512, 512,
                         texture, PVR_FILTER_NONE);
        cxt.gen.culling = PVR_CULLING_NONE;
        pvr_poly_compile(&hdr, &cxt);
    }
    if (selected != drawn) {
        drawn = selected;
        memset(pixels, 0, sizeof(pixels));
        bfont_draw_str_ex(pixels, 512, 0xFFE0, 0, 16, false, "RED TWO - NIVELES");
        bfont_draw_str_ex(pixels + 512 * 28, 512, 0x8410, 0, 16, false, "A: empezar  izq/der: saltar");
        int first = selected - MENU_ROWS / 2;
        if (first > ENTRIES - MENU_ROWS) first = ENTRIES - MENU_ROWS;
        if (first < 0) first = 0;
        for (int i = first; i < first + MENU_ROWS && i < ENTRIES; i++) {
            char line[48];
            snprintf(line, sizeof(line), "%c %s", i == selected ? '>' : ' ', entries[i].label);
            bfont_draw_str_ex(pixels + 512 * (64 + 25 * (i - first)), 512, i == selected ? 0xFFFF : 0xAD55,
                              0, 16, false, line);
        }
        pvr_wait_render_done();
        pvr_txr_load(pixels, texture, sizeof(pixels));
    }
    pvr_list_begin(PVR_LIST_OP_POLY);
    pvr_prim(&hdr, sizeof(hdr));
    const float x = 64, y = 16;
    for (int i = 0; i < 4; i++) {
        pvr_vertex_t v = {};
        v.flags = i == 3 ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX;
        v.x = x + (i & 2 ? 512 : 0);
        v.y = y + (i & 1 ? 0 : 448);
        v.z = 1;
        v.u = i & 2 ? 1 : 0;
        v.v = i & 1 ? 0 : 448.0f / 512;
        v.argb = 0xFFFFFFFF;
        pvr_prim(&v, sizeof(v));
    }
    pvr_list_finish();
}

// -1: no test pick; ENTRIES: go through them all.
static int read_pick(void) {
    char text[8] = {};
    file_t f = fs_open("/cd/pick.txt", O_RDONLY);
    if (f < 0) return -1;
    fs_read(f, text, sizeof(text) - 1);
    fs_close(f);
    if (!strncmp(text, "tour", 4)) return ENTRIES;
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

    list_ships();
    printf("red_two_dc: %d ships\n", name_count);

    static Ship ship;
    Mode mode = MENU;
    int current = 0, loaded = -1, selected = 0;
    float yaw = 0.6f, pitch = 0.5f, zoom = 2.3f;
    bool touched = false;
    uint32_t held = 0, shown = 0;
    unsigned timed = 0;
    uint64_t since = 0, last = 0, idle = timer_ms_gettime64(), entered = 0;
    const int pick = read_pick();
    const bool tour = pick == ENTRIES;
    int start = tour ? 0 : pick;  // entry to go into now, or -1
    for (unsigned frame = 0;; frame++) {
        maple_device_t* pad = maple_enum_type(0, MAPLE_FUNC_CONTROLLER);
        cont_state_t* st = pad ? (cont_state_t*)maple_dev_status(pad) : nullptr;
        uint32_t pressed = 0;
        if (st) {
            pressed = st->buttons & ~held;
            held = st->buttons;
        }
        const uint64_t now = timer_ms_gettime64();
        if (tour && mode != MENU && now - entered > TOUR_SECONDS * 1000) {
            game_free();
            mode = MENU;
            start = (selected + 1) % (ENTRIES - 1);
        }
        if (start >= 0) {
            selected = start;
            start = -1;
            const Entry& e = entries[selected];
            timed = 0;
            since = 0;
            last = 0;
            loaded = -1;
            if (e.path && !e.path[0]) {
                mode = VIEWER;
            } else if (game_start(e.path, e.phase)) {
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
        if (mode == MENU) {
            if (pressed) idle = now;
            if (pressed & CONT_DPAD_DOWN) selected = (selected + 1) % ENTRIES;
            if (pressed & CONT_DPAD_UP) selected = (selected + ENTRIES - 1) % ENTRIES;
            if (pressed & CONT_DPAD_RIGHT)
                selected = selected + MENU_ROWS < ENTRIES ? selected + MENU_ROWS : ENTRIES - 1;
            if (pressed & CONT_DPAD_LEFT) selected = selected > MENU_ROWS ? selected - MENU_ROWS : 0;
            if (pressed & (CONT_A | CONT_START)) start = selected;
            else if (now - idle > IDLE_SECONDS * 1000) start = 0;
            pvr_wait_ready();
            pvr_scene_begin();
            draw_menu(selected);
            pvr_scene_finish();
            continue;
        }
        if ((pressed & CONT_Y) && (mode == VIEWER || game_may_leave())) {
            game_free();
            free_ship(&ship);
            mode = MENU;
            idle = now;
            continue;
        }
        if (mode == MISSION) {
            pvr_wait_ready();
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
            if (tapped & CONT_DPAD_RIGHT) current = (current + 1) % name_count;
            if (tapped & CONT_DPAD_LEFT) current = (current + name_count - 1) % name_count;
        }
        if (!touched) {
            yaw += 0.01f;
            current = (frame / TOUR_FRAMES) % name_count;
        }
        if (current != loaded) {
            bool ok = load_ship(names[current], &ship);
            printf("red_two_dc: %s %s, %d textures, %u KB video memory free\n", names[current],
                   ok ? "loaded" : "FAILED", ship.texture_count,
                   (unsigned)(pvr_mem_available() / 1024));
            loaded = current;
            timed = 0;
            since = timer_ms_gettime64();
        }

        pvr_wait_ready();
        pvr_scene_begin();
        pvr_list_begin(PVR_LIST_OP_POLY);
        draw(&ship, yaw, pitch, ship.radius * zoom);
        pvr_list_finish();
        pvr_scene_finish();

        // Average over a few seconds; the clock restarts after each load.
        if (++timed == TOUR_FRAMES - 1) {
            printf("red_two_dc: %s %.1f fps\n", names[current],
                   timed * 1000.0f / (float)(timer_ms_gettime64() - since));
            timed = 0;
            since = timer_ms_gettime64();
        }
    }
    free_ship(&ship);
    return 0;
}
