#ifndef RA2_SIM_CLOCK_H
#define RA2_SIM_CLOCK_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

/* The offline Fastest setting has a zero engine delay. Its existing Linux
 * limit is 60 simulation ticks per second. Network and timed settings run
 * under the engine's own clock. Never synthesize ticks or skip guest work. */
enum { RA2_FASTEST_TICKS_PER_SECOND = 60 };

typedef struct {
    uint64_t deadline, sample_start, previous, longest;
    unsigned ticks;
    int player_mode, delay;
    int stats;  /* 0 uninitialized, -1 disabled, 1 measuring */
} ra2_sim_clock;

static inline uint64_t ra2_sim_interval(unsigned player_mode, unsigned delay, uint64_t hz) {
    if ((player_mode != 0 && player_mode != 5) || delay != 0) return 0;
    return (hz + RA2_FASTEST_TICKS_PER_SECOND - 1) / RA2_FASTEST_TICKS_PER_SECOND;
}

static inline uint64_t ra2_sim_wait(const ra2_sim_clock *clock, uint64_t now, uint64_t interval) {
    return clock->deadline > now && clock->deadline - now <= interval ? clock->deadline - now : 0;
}

static inline void ra2_sim_tick(ra2_sim_clock *clock, uint64_t now, uint64_t hz, uint64_t interval,
                                int player_mode, int delay) {
    /* Preserve cadence across ordinary sleep jitter. Rebase after a longer
     * stall so the game does not issue ticks in a catch-up burst. */
    clock->deadline = !interval ? 0 :
        clock->deadline && now >= clock->deadline && now - clock->deadline < interval / 4
        ? clock->deadline + interval : now + interval;

    if (!clock->stats) {
        const char *enabled = getenv("RA2_SIM_STATS");
        clock->stats = enabled && *enabled == '1' ? 1 : -1;
    }
    if (clock->stats < 0) return;
    if (!clock->previous || clock->player_mode != player_mode || clock->delay != delay || now < clock->previous) {
        clock->previous = clock->sample_start = now;
        clock->longest = clock->ticks = 0;
        clock->player_mode = player_mode;
        clock->delay = delay;
        return;
    }
    uint64_t gap = now - clock->previous;
    if (gap > clock->longest) clock->longest = gap;
    clock->previous = now;
    clock->ticks++;
    uint64_t elapsed = now - clock->sample_start;
    if (elapsed < 2 * hz) return;
    fprintf(stderr, "[simulation] %.1f ticks/s, longest gap %.1f ms, %s (mode %d, delay %d)\n",
            (double)clock->ticks * hz / elapsed, 1000.0 * clock->longest / hz,
            interval ? "offline Fastest" : "engine timing", player_mode, delay);
    clock->sample_start = now;
    clock->longest = clock->ticks = 0;
}

#endif
