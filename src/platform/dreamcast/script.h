// The mission rules of the level file, run as the game's interpreter does:
// counters, event bits and timers, "if all conditions then actions", once
// unless a rule asks to repeat. No platform code: the self-test runs on a PC.
#pragma once
#include <stddef.h>
#include <stdint.h>

#define SCRIPT_GLOBAL 0xFFFFFFFFu

struct Script {
    static const int MAX_RULES = 512, TIMERS = 64;
    struct Rule {
        uint32_t owner;       // SCRIPT_GLOBAL, or whatever the loader chose
        const uint8_t* code;  // big-endian, as in the level file
        bool active;
    };
    Rule rules[MAX_RULES];
    int count;
    int32_t vars[256];
    uint32_t bits[4];
    float timers[TIMERS];  // seconds left while running
    uint64_t running, expired;
    int result;  // 0 playing, 1 won, -1 lost

    void reset();
    bool add(uint32_t owner, const uint8_t* code, size_t size);
    void update(float dt);        // timers, then the global rules
    void event(uint32_t owner);   // that object was destroyed
    void set_bit(int bit) { bits[bit >> 5 & 3] |= 1u << (bit & 31); }
    bool bit(int b) const { return bits[b >> 5 & 3] >> (b & 31) & 1; }

private:
    bool holds(const uint8_t* at) const;
    void run(Rule& rule);
};
