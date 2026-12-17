// Opcodes read from the game's interpreter (7FC94808 in the PAL executable).
// Implemented: and/or, timers, counters, event bits, repeat and mission end, distance
// between two objects (0b), flight destroyed (0d) and what is left of an object (0f).
// Left out: the other conditions (never true here) and the actions that drive voices,
// cameras, splines and formations.
#include "script.h"

#include <math.h>
#include <math.h>
#include <string.h>

static uint32_t be32(const uint8_t* p) {
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

void Script::reset() { memset(this, 0, sizeof(*this)); }

// A rule: u8 active, u8 conditions, u8 actions, 0, u16 words, 0; then the
// instructions, each u8 opcode, u8 words, u16 argument and any values.
bool Script::add(uint32_t owner, const uint8_t* code, size_t size) {
    if (count >= MAX_RULES || size < 8) return false;
    const uint8_t* p = code + 8;
    for (int i = code[1] + code[2]; i; i--) {
        if (p + 4 > code + size || !p[1] || p + 4 * p[1] > code + size) return false;
        p += 4 * p[1];
    }
    rules[count++] = {owner, code, code[0] != 0};
    return true;
}

static bool compare(int32_t a, int how, int32_t b) {
    switch (how) {
        case 0: return a == b;
        case 1: return a != b;
        case 2: return a < b;
        case 3: return a <= b;
        case 4: return a > b;
        case 5: return a >= b;
    }
    return false;
}

bool Script::holds(const uint8_t* at) const {
    const int hi = at[2], lo = at[3];
    const uint32_t value = at[1] > 1 ? be32(at + 4) : 0;
    switch (at[0]) {
        case 0x11: return (expired >> (hi & 63) & 1) == (uint64_t)(lo != 0);
        case 0x14: return (hi & 128 && bit(hi & 127)) == (lo != 0);  // a read without the 0x80 mark is always 0
        case 0x13: return compare(vars[hi], lo, (int32_t)value);
        case 0x12: return compare(vars[hi & 127], lo, vars[value >> 24 & 127]);
        case 0x0b: {  // two objects within a distance (byte 10 set) or farther apart (clear)
            float a[3], b[3], limit;
            memcpy(&limit, &value, 4);
            bool near = where && where(hi << 8 | lo, a) && where(at[8] << 8 | at[9], b);
            if (near) {
                const float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];
                near = x * x + y * y + z * z <= limit * limit;
            }
            return near == (at[10] != 0);
        }
        case 0x0d: {  // a flight is destroyed (mode 0) or still flying (mode 1); false if it is not there
            const int h = health ? health(hi << 8 | lo) : -1;
            return h >= 0 && (h == 0) == !(value >> 24);
        }
        case 0x0f: {  // what is left of an object: mode 0 at least the percentage, mode 1 less than it
            if (!health) return false;
            const int h = health(hi << 8 | lo), from = value >> 16 & 255;
            if (h < 0) return !(value >> 24);  // not there yet: nothing destroyed
            return value >> 24 ? h < from : h >= from;
        }
    }
    return false;
}

void Script::run(Rule& rule) {
    const uint8_t* p = rule.code + 8;
    bool met = true, done = false;  // groups of "and", joined by 0x10 = "or"
    for (int i = 0; i < rule.code[1]; i++, p += 4 * p[1]) {
        if (p[0] == 0x10) {
            done = done || met;
            met = true;
        } else {
            met = met && holds(p);
        }
    }
    if (!met && !done) return;
    bool repeat = false;
    for (int i = 0; i < rule.code[2]; i++, p += 4 * p[1]) {
        const int hi = p[2], lo = p[3], arg = hi << 8 | lo;
        const uint32_t value = p[1] > 1 ? be32(p + 4) : 0;
        switch (p[0]) {
            case 0x2f:  // end of the mission: no reason given means it was won
                if (!result) result = arg ? -1 : 1, ended_by = &rule;
                break;
            case 0x41:  // start a flight: its id; a value of 0 is not a start
                if (value >> 16 && wakes < 64) wake[wakes++] = (uint16_t)arg;
                break;
            case 0x4b: repeat = true; break;
            case 0x4d: {
                float seconds;
                memcpy(&seconds, &value, 4);
                timers[lo & 63] = seconds;
                running |= 1ull << (lo & 63);
                expired &= ~(1ull << (lo & 63));
                break;
            }
            case 0x50: vars[lo] = (int32_t)value; break;
            case 0x51: vars[value >> 16 & 255] += value >> 24 ? -arg : arg; break;
            case 0x54:
                if (hi) set_bit(lo & 127);
                else bits[lo >> 5 & 3] &= ~(1u << (lo & 31));
                break;
        }
    }
    if (!repeat) rule.active = false;
}

void Script::update(float dt) {
    for (int i = 0; i < TIMERS; i++)
        if (running >> i & 1 && (timers[i] -= dt) <= 0) {
            running &= ~(1ull << i);
            expired |= 1ull << i;
        }
    for (int i = 0; i < count; i++)
        if (rules[i].owner == SCRIPT_GLOBAL && rules[i].active) run(rules[i]);
}

void Script::event(uint32_t owner) {
    for (int i = 0; i < count; i++)
        if (rules[i].owner == owner) run(rules[i]);
}

#ifdef SCRIPT_TEST
// g++ -DSCRIPT_TEST script.cpp && ./a.out
#include <assert.h>
#include <stdio.h>
int main() {
    static Script s;
    s.reset();
    // once: v1 = 2, timer 3 = 1 s
    static const uint8_t init[] = {1, 0, 2, 0, 0, 4, 0, 0, 0x50, 2, 0, 1, 0, 0, 0, 2,
                                   0x4d, 2, 0, 3, 0x3f, 0x80, 0, 0};
    // if v1 >= 3 and timer 3 done: win
    static const uint8_t win[] = {1, 2, 1, 0, 0, 4, 0, 0, 0x13, 2, 1, 5, 0, 0, 0, 3,
                                  0x11, 1, 3, 1, 0x2f, 1, 0, 0};
    // on death: v1 += 1, set bit 13
    static const uint8_t died[] = {1, 0, 2, 0, 0, 3, 0, 0, 0x51, 2, 0, 1, 0, 1, 0, 0,
                                   0x54, 1, 1, 13};
    assert(s.add(SCRIPT_GLOBAL, init, sizeof(init)) && s.add(SCRIPT_GLOBAL, win, sizeof(win)));
    assert(s.add(7, died, sizeof(died)) && !s.add(7, died, sizeof(died) - 4));
    static const uint8_t start[] = {1, 0, 1, 0, 0, 2, 0, 0, 0x41, 2, 0, 0x11, 0, 1, 0, 0};
    assert(s.add(SCRIPT_GLOBAL, start, sizeof(start)));
    s.update(0.5f);
    assert(s.wakes == 1 && s.wake[0] == 0x11);
    assert(s.vars[1] == 2 && !s.result);
    s.event(7);
    assert(s.vars[1] == 3 && s.bit(13));
    s.update(0.4f);
    assert(!s.result && s.vars[1] == 3);  // the first rule ran once
    s.update(0.7f);
    assert(s.result == 1);
    // v1 == 0 or v1 == 3: set bit 2
    static const uint8_t either[] = {1, 3, 1, 0, 0, 6, 0, 0, 0x13, 2, 1, 0, 0, 0, 0, 0,
                                     0x10, 1, 0, 0, 0x13, 2, 1, 0, 0, 0, 0, 3, 0x54, 1, 1, 2};
    assert(s.add(SCRIPT_GLOBAL, either, sizeof(either)));
    s.update(0);
    assert(s.bit(2));
    puts("ok");
}
#endif
