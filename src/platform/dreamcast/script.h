// The mission rules of the level file, run as the game's interpreter does:
// counters, event bits and timers, "if all conditions then actions", once
// unless a rule asks to repeat. No platform code: the self-test runs on a PC.
#pragma once
#include <stddef.h>
#include <stdint.h>

#define SCRIPT_GLOBAL 0xFFFFFFFFu

struct Script {
    static const int MAX_RULES = 1024, TIMERS = 64;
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
    const Rule* ended_by;  // the rule that said so, for the log
    uint16_t wake[64];  // ids of objects the rules started; the game empties it
    int wakes;
    // What the level's objects are doing, which the game answers (null: nothing is known).
    bool (*where)(uint16_t id, float at[3]);  // false when it has no place
    int (*health)(uint16_t id);               // -1 not there (yet), 0 destroyed, else 1..100 per cent

    void reset();
    bool add(uint32_t owner, const uint8_t* code, size_t size);
    void update(float dt);        // timers, then the global rules
    void event(uint32_t owner);   // that object was destroyed
    int live() const {  // rules still waiting to run
        int n = 0;
        for (int i = 0; i < count; i++) n += rules[i].active;
        return n;
    }
    void set_bit(int bit) { bits[bit >> 5 & 3] |= 1u << (bit & 31); }
    bool bit(int b) const { return bits[b >> 5 & 3] >> (b & 31) & 1; }

private:
    bool holds(const uint8_t* at) const;
    void run(Rule& rule);
};
