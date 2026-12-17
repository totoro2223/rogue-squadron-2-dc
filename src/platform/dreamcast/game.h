#pragma once
#include <kos.h>

// Starts a level: path of a world.py file, or nullptr for the first mission
// (level.py) at that phase. False if the disc does not have it.
bool game_start(const char* path, int first_phase);
void game_free(void);      // gives the video memory back
bool game_may_leave(void); // paused or over: the caller may go back to the menu
// Advances dt seconds and draws the whole scene (between scene_begin and
// scene_finish). Returns the triangles sent.
unsigned game_frame(const cont_state_t* pad, uint32_t pressed, float dt);
