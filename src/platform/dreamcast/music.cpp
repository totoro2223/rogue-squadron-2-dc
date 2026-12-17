#include "music.h"
#include <dc/sound/sound.h>
#include <dc/sound/sfxmgr.h>
#include <malloc.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

namespace {
struct Event { uint32_t tick; uint8_t sample, note, velocity, pad; uint16_t length, pad2; };
struct Sample { sfxhnd_t handle; uint16_t rate; uint8_t root, loops; uint32_t loop_start, loop_end; };
struct Voice { int channel; uint32_t off; bool loops; };

const int MAX_SAMPLES = 40, MAX_VOICES = 40;
bool ready;
bool playing;
Sample samples[MAX_SAMPLES];
int sample_count;
Event* events;
uint32_t event_count, next_event;
float tempo, ticks_per_quarter, tick;
uint64_t last_ms;
Voice voices[MAX_VOICES];
int voice_count;
}  // namespace

void music_init(void) {
    ready = snd_init() == 0;
    printf("red_two_dc: sound %s\n", ready ? "ready" : "FAILED");
}

void music_stop(void) {
    if (!ready) return;
    for (int i = 0; i < voice_count; i++) snd_sfx_stop(voices[i].channel);
    voice_count = 0;
    playing = false;
    for (int i = 0; i < sample_count; i++)  // only its own: the game's effects stay
        if (samples[i].handle != SFXHND_INVALID) snd_sfx_unload(samples[i].handle);
    free(events);
    events = nullptr;
    sample_count = 0;
}

bool music_play(const char* name) {
    if (!ready) return false;
    music_stop();
    char path[48];
    snprintf(path, sizeof(path), "/cd/mus/%s.r2b", name);
    file_t f = fs_open(path, O_RDONLY);
    if (f < 0) return false;
    size_t size = fs_total(f);
    uint8_t* file = (uint8_t*)memalign(32, size);
    bool ok = file && fs_read(f, file, size) == (ssize_t)size;
    fs_close(f);
    if (!ok || memcmp(file, "R2B1", 4)) {
        free(file);
        return false;
    }
    struct { uint16_t bpm, tpq, samples, zero; uint32_t events; } head;
    memcpy(&head, file + 4, sizeof(head));
    const uint8_t* p = file + 4 + sizeof(head);
    const uint8_t* end = file + size;
    for (int i = 0; i < head.samples && i < MAX_SAMPLES; i++) {
        struct { uint16_t rate; uint8_t root, loops; uint32_t start, stop, bytes; } s;
        if (end - p < (int)sizeof(s)) break;
        memcpy(&s, p, sizeof(s));
        p += sizeof(s);
        if (s.bytes > (size_t)(end - p)) break;
        // a WAV in memory for the sound manager: Yamaha ADPCM, mono
        uint8_t* wav = (uint8_t*)malloc(44 + s.bytes);
        uint32_t riff = 36 + s.bytes, fmt = 16, rate = s.rate, bytes_per_s = s.rate / 2, data = s.bytes;
        uint16_t format = 0x20, channels = 1, align = 1, bits = 4;
        memcpy(wav, "RIFF", 4); memcpy(wav + 4, &riff, 4); memcpy(wav + 8, "WAVEfmt ", 8); memcpy(wav + 16, &fmt, 4);
        memcpy(wav + 20, &format, 2); memcpy(wav + 22, &channels, 2); memcpy(wav + 24, &rate, 4);
        memcpy(wav + 28, &bytes_per_s, 4); memcpy(wav + 32, &align, 2); memcpy(wav + 34, &bits, 2);
        memcpy(wav + 36, "data", 4); memcpy(wav + 40, &data, 4); memcpy(wav + 44, p, s.bytes);
        samples[sample_count] = {snd_sfx_load_buf((char*)wav), s.rate, s.root, s.loops, s.start, s.stop};
        free(wav);
        sample_count++;
        p += s.bytes;
    }
    events = (Event*)memalign(32, (head.events ? head.events : 1) * sizeof(Event));
    event_count = head.events;
    if (events && (size_t)(end - p) >= event_count * sizeof(Event)) memcpy(events, p, event_count * sizeof(Event));
    else event_count = 0;
    free(file);
    tempo = head.bpm;
    ticks_per_quarter = head.tpq;
    tick = 0;
    next_event = 0;
    last_ms = timer_ms_gettime64();
    playing = event_count > 0;
    printf("red_two_dc: music %s, %d samples, %u notes\n", name, sample_count, (unsigned)event_count);
    return playing;
}

void music_update(void) {
    if (!playing) return;
    const uint64_t now = timer_ms_gettime64();
    float dt = (now - last_ms) * 0.001f;
    last_ms = now;
    if (dt > 0.1f) dt = 0.1f;
    tick += dt * tempo * ticks_per_quarter / 60.0f;
    // note offs
    for (int i = 0; i < voice_count;) {
        if (voices[i].off <= tick) {
            if (voices[i].loops) snd_sfx_stop(voices[i].channel);
            voices[i] = voices[--voice_count];
        } else {
            i++;
        }
    }
    while (next_event < event_count && events[next_event].tick <= tick) {
        const Event& e = events[next_event++];
        if (e.sample >= sample_count || samples[e.sample].handle == SFXHND_INVALID) continue;
        if (voice_count == MAX_VOICES) continue;
        const Sample& s = samples[e.sample];
        sfx_play_data_t play = {};
        play.chn = -1;
        play.idx = s.handle;
        play.vol = e.velocity * 3 / 4 + 20;
        play.pan = 128;
        play.loop = s.loops;
        play.loopstart = s.loop_start;
        play.loopend = s.loop_end;
        float freq = s.rate * powf(2.0f, ((int)e.note - (int)s.root) / 12.0f);
        play.freq = (int)fminf(fmaxf(freq, 1000.0f), 96000.0f);
        int chn = snd_sfx_play_ex(&play);
        if (chn >= 0) voices[voice_count++] = {chn, (uint32_t)e.tick + e.length, s.loops != 0};
    }
    if (next_event >= event_count && voice_count == 0) {  // the song ends: again
        tick = 0;
        next_event = 0;
    }
}
