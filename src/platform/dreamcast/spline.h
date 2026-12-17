// The level's flight paths: uniform cubic B-splines over control points.
// Self-test: g++ -x c++ -DSPLINE_TEST spline.h
#pragma once
#include <math.h>

struct Spline {
    const float* points;  // x, y, z each
    int count;            // control points; u runs 0 .. count - 3

    // Position and derivative by u.
    void at(float u, float pos[3], float along[3]) const {
        int i = (int)u;
        i = i > count - 4 ? count - 4 : i < 0 ? 0 : i;
        const float t = u - i, s = 1 - t;
        const float w[4] = {s * s * s / 6, (3 * t * t * t - 6 * t * t + 4) / 6,
                            (-3 * t * t * t + 3 * t * t + 3 * t + 1) / 6, t * t * t / 6};
        const float d[4] = {-s * s / 2, (3 * t * t - 4 * t) / 2, (-3 * t * t + 2 * t + 1) / 2, t * t / 2};
        const float* p = points + 3 * i;
        for (int k = 0; k < 3; k++) {
            pos[k] = w[0] * p[k] + w[1] * p[3 + k] + w[2] * p[6 + k] + w[3] * p[9 + k];
            along[k] = d[0] * p[k] + d[1] * p[3 + k] + d[2] * p[6 + k] + d[3] * p[9 + k];
        }
    }

    // A loop repeats its first three points at the end.
    bool closed() const {
        for (int k = 0; k < 9; k++)
            if (fabsf(points[k] - points[3 * (count - 3) + k]) > 1) return false;
        return true;
    }

    float nearest(float x, float y, float z) const {
        float best = 0, near = 1e30f, p[3], d[3];
        for (float u = 0; u <= count - 3; u += 0.125f) {
            at(u, p, d);
            const float r = (p[0] - x) * (p[0] - x) + (p[1] - y) * (p[1] - y) + (p[2] - z) * (p[2] - z);
            if (r < near) near = r, best = u;
        }
        return best;
    }
};

#ifdef SPLINE_TEST
#include <assert.h>
#include <stdio.h>
int main() {
    // evenly spaced points on a line: the curve runs from the 2nd to the 2nd last
    const float line[] = {0, 0, 0, 6, 0, 0, 12, 0, 0, 18, 0, 0, 24, 0, 0};
    const Spline s = {line, 5};
    float p[3], d[3];
    s.at(0, p, d);
    assert(fabsf(p[0] - 6) < 1e-4f && fabsf(d[0] - 6) < 1e-4f);
    s.at(2, p, d);
    assert(fabsf(p[0] - 18) < 1e-4f && fabsf(d[0] - 6) < 1e-4f);
    assert(s.nearest(12.1f, 3, 0) == 1 && !s.closed());
    const float loop[] = {0, 0, 0, 9, 0, 0, 0, 0, 9, 0, 0, 0, 9, 0, 0, 0, 0, 9};
    assert((Spline{loop, 6}).closed());
    puts("ok");
}
#endif
