#include "effects.h"

#include <dc/sound/sfxmgr.h>
#include <dc/sound/sound.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>

#define FRAME_BYTES (64 * 64 * 2)

static sfxhnd_t handles[SOUNDS];
static pvr_poly_hdr_t frames[EXPLOSION_FRAMES];
static bool have_frames;
static int engine_channel = -1;

void effects_init(void) {
    static bool done;
    if (done) return;
    done = true;

    static const char* names[SOUNDS] = {"laser", "enemy", "explosion", "blast", "torpedo", "hit", "flyby", "engine"};
    snd_init();
    int loaded = 0;
    for (int i = 0; i < SOUNDS; i++) {
        char path[32];
        snprintf(path, sizeof(path), "/cd/sfx/%s.wav", names[i]);
        handles[i] = snd_sfx_load(path);
        loaded += handles[i] != SFXHND_INVALID;
    }

    file_t f = fs_open("/cd/explo.r2x", O_RDONLY);
    uint8_t* pixels = (uint8_t*)memalign(32, FRAME_BYTES);
    pvr_ptr_t video = pvr_mem_malloc(FRAME_BYTES * EXPLOSION_FRAMES);
    have_frames = f >= 0 && pixels && video;
    for (int i = 0; have_frames && i < EXPLOSION_FRAMES; i++) {
        have_frames = fs_read(f, pixels, FRAME_BYTES) == FRAME_BYTES;
        pvr_ptr_t at = (uint8_t*)video + i * FRAME_BYTES;
        pvr_txr_load_ex(pixels, at, 64, 64, PVR_TXRLOAD_16BPP);
        pvr_poly_cxt_t cxt;
        pvr_poly_cxt_txr(&cxt, PVR_LIST_TR_POLY, PVR_TXRFMT_RGB565 | PVR_TXRFMT_TWIDDLED, 64, 64, at,
                         PVR_FILTER_BILINEAR);
        cxt.gen.culling = PVR_CULLING_NONE;
        cxt.blend.src = PVR_BLEND_ONE;  // black adds nothing
        cxt.blend.dst = PVR_BLEND_ONE;
        pvr_poly_compile(&frames[i], &cxt);
    }
    if (f >= 0) fs_close(f);
    free(pixels);
    printf("red_two_dc: %d of %d sounds, explosion %s\n", loaded, (int)SOUNDS, have_frames ? "loaded" : "MISSING");
}

void sound(Sound which, float volume) {
    if (handles[which] != SFXHND_INVALID && volume > 0.02f)
        snd_sfx_play(handles[which], (int)(volume > 1 ? 255 : volume * 255), 128);
}

void engine(bool on) {
    if (on == (engine_channel >= 0) || handles[SND_ENGINE] == SFXHND_INVALID) return;
    if (!on) {
        snd_sfx_stop(engine_channel);
        snd_sfx_chn_free(engine_channel);
        engine_channel = -1;
        return;
    }
    engine_channel = snd_sfx_chn_alloc();
    if (engine_channel < 0) return;
    sfx_play_data_t data = {};
    data.chn = engine_channel;
    data.idx = handles[SND_ENGINE];
    data.vol = 90;
    data.pan = 128;
    data.loop = 1;
    snd_sfx_play_ex(&data);
}

const pvr_poly_hdr_t* explosion_frame(int frame) {
    return have_frames ? &frames[frame] : nullptr;
}
