// The height field of a level, as world.py packs it, drawn in chunks.
#pragma once
#include <kos.h>

struct TerrainLook {
    uint32_t ground, haze, sky;  // 0xRRGGBB
    int detail;                  // the ground's texture: 0 sand, 1 snow, 2 grass, 3 rock
};

// points: width*depth s8 heights then width*depth u8 light; must outlive the terrain.
// It repeats every width-1, depth-1 cells; lift raises it, in metres.
bool terrain_set(const void* points, int width, int depth, float cell, float step, float lift,
                 const TerrainLook& look);
void terrain_free(void);
float terrain_height(float x, float z);  // far below if there is none
// Sky and ground from that camera. Call inside an opaque list. Returns the triangles sent.
unsigned terrain_draw(float x, float y, float z, float yaw, float pitch);
