#pragma once
#include <kos.h>

// Sounds and the explosion animation that effects.py takes from the disc.
enum Sound { SND_LASER, SND_ENEMY, SND_EXPLOSION, SND_BLAST, SND_TORPEDO, SND_HIT, SND_FLYBY, SND_ENGINE, SOUNDS };

#define EXPLOSION_FRAMES 16

void effects_init(void);  // once; what is missing stays silent or unseen
void sound(Sound which, float volume = 1);
void engine(bool on);     // the looping engine
// The polygon header of one frame (additive, translucent list); null without it.
const pvr_poly_hdr_t* explosion_frame(int frame);
