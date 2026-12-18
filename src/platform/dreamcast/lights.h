// The lights of this frame: explosions, bolts, the torpedo. The ground adds them per vertex, a model takes what
// reaches its middle as the hardware's offset colour.
#pragma once
#include <stdint.h>

#define MAX_LIGHTS 8

struct Light {
    float x, y, z, radius, r, g, b;  // the colour in 0..255, at the centre
};
inline Light lights[MAX_LIGHTS];
inline int light_count;

// 0x00RRGGBB arriving at a point.
static inline uint32_t light_at(float x, float y, float z) {
    float r = 0, g = 0, b = 0;
    for (int i = 0; i < light_count; i++) {
        const Light& l = lights[i];
        const float dx = x - l.x, dy = y - l.y, dz = z - l.z, far = dx * dx + dy * dy + dz * dz;
        if (far >= l.radius * l.radius) continue;
        const float k = 1 - far / (l.radius * l.radius);
        r += l.r * k, g += l.g * k, b += l.b * k;
    }
    return (uint32_t)(r < 255 ? r : 255) << 16 | (uint32_t)(g < 255 ? g : 255) << 8 | (uint32_t)(b < 255 ? b : 255);
}

static inline uint32_t brighten(uint32_t argb, uint32_t light) {
    uint32_t out = argb & 0xFF000000;
    for (int at = 0; at < 24; at += 8) {
        const uint32_t sum = (argb >> at & 255) + (light >> at & 255);
        out |= (sum < 255 ? sum : 255) << at;
    }
    return out;
}
