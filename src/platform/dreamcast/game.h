#pragma once
#include <kos.h>

// Starts a level: path of a world.py file, or nullptr for the first mission
// (level.py) at that phase. False if the disc does not have it.
bool game_start(const char* path, int first_phase, bool autoplay, const char* label = nullptr);
void game_free(void);      // gives the video memory back
bool game_may_leave(void); // paused or over: the caller may go back to the menu
// Advances dt seconds and draws the whole scene (between scene_begin and
// scene_finish). Returns the triangles sent.
void game_waited(uint64_t us);  // time the caller spent waiting for the PVR this frame
void game_set_debug(bool on);   // the meter over the game
bool game_debug(void);
unsigned game_frame(const cont_state_t* pad, uint32_t pressed, float dt);
