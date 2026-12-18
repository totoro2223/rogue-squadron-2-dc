// The hot loops in SH4 assembly. Vertices are the 28 bytes level.py and pack.py write:
// x, y, z, u, v (floats), argb, end.
#pragma once
#include <dc/matrix.h>
#include <dc/pvr.h>
#include <stdint.h>

// The X-wing's S-foils: how far the game's animation turns each diagonal pair to open them.
#define FOIL_ANGLE 0.1745329f  // 10 degrees
#define FOIL_SECONDS 0.8f      // 24 frames at 30

// 1/z for z > 0, without the divide.
static inline float rcp(float z) {
    asm("fsrra %0" : "+f"(z));
    return z * z;
}

// Fills `out` so that one ftrv gives (screen x * w, screen y * w, w): x, y, z and t are the camera-space
// images of the model axes and its origin (right, up, ahead); fx, fy the focal lengths, cx, cy the centre.
static inline void sh4_screen_matrix(matrix_t* out, const float* x, const float* y, const float* z, const float* t,
                                     float fx, float fy, float cx, float cy) {
    const float* column[4] = {x, y, z, t};
    for (int c = 0; c < 4; c++) {
        (*out)[c][0] = fx * column[c][0] + cx * column[c][2];
        (*out)[c][1] = -fy * column[c][1] + cy * column[c][2];
        (*out)[c][2] = column[c][2];
        (*out)[c][3] = c == 3;
    }
}

// Transforms, projects and sends `count` strip vertices, all ahead of the near plane, by the screen matrix
// loaded in XMTRX. Depth written is zs / w + zb. Send the polygon header first.
static __attribute__((noinline)) void sh4_strips(const void* vertices, uint32_t count, float zs = 1.0f, float zb = 0.0f,
                                                  uint32_t offset = 0) {
    if (!count) return;
    register float scale asm("fr6") = zs;
    register float bias asm("fr7") = zb;
    uint32_t queue = (uint32_t)pvr_dr_target(), d, argb, end;  // the two store queues take turns
    asm volatile(
        "1:\n\t"
        "fmov.s @%[s]+, fr0\n\t"
        "fmov.s @%[s]+, fr1\n\t"
        "fmov.s @%[s]+, fr2\n\t"
        "fldi1 fr3\n\t"
        "fmov.s @%[s]+, fr4\n\t"
        "ftrv xmtrx, fv0\n\t"
        "fmov.s @%[s]+, fr5\n\t"
        "mov.l @%[s]+, %[argb]\n\t"
        "mov.l @%[s]+, %[end]\n\t"
        "mov r0, %[d]\n\t"
        "fsrra fr2\n\t"
        "add #32, %[d]\n\t"
        "fmul fr2, fr2\n\t"  // 1 / w
        "mov.l %[offset], @-%[d]\n\t"
        "fmul fr2, fr0\n\t"
        "mov.l %[argb], @-%[d]\n\t"
        "fmul fr2, fr1\n\t"
        "fmov.s fr5, @-%[d]\n\t"
        "fmul fr6, fr2\n\t"
        "fmov.s fr4, @-%[d]\n\t"
        "fadd fr7, fr2\n\t"
        "fmov.s fr2, @-%[d]\n\t"
        "tst %[end], %[end]\n\t"
        "fmov.s fr1, @-%[d]\n\t"
        "bt/s 2f\n\t"
        "mov %[vertex], %[end]\n\t"  // in the delay slot: both ways
        "mov %[last], %[end]\n"
        "2:\n\t"
        "fmov.s fr0, @-%[d]\n\t"
        "mov.l %[end], @-%[d]\n\t"
        "pref @%[d]\n\t"
        "dt %[n]\n\t"
        "bf/s 1b\n\t"
        "xor #32, r0\n\t"
        : [s] "+r"(vertices), [n] "+r"(count), "+z"(queue), [d] "=&r"(d), [argb] "=&r"(argb), [end] "=&r"(end)
        : [offset] "r"(offset), [vertex] "r"(PVR_CMD_VERTEX), [last] "r"(PVR_CMD_VERTEX_EOL), "f"(scale), "f"(bias)
        : "fr0", "fr1", "fr2", "fr3", "fr4", "fr5", "t", "memory");
}
