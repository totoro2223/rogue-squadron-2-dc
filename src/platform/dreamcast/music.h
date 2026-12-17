// The music: songs of the disc (mus/*.r2b, from tools/dreamcast/music.py) played by a sequencer on the AICA.
#pragma once
#include <kos.h>

void music_init(void);                // once at start (sound driver)
bool music_play(const char* name);    // "menu", "t00" to "t10": loads its samples into sound RAM and starts
void music_stop(void);
void music_update(void);              // every frame: fires the notes that are due
