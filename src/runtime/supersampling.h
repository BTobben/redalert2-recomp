/* Sample positions in one output pixel, shared by the desktop presenters. */
#pragma once

enum { RENDER_SAMPLE_CHOICES = 4, RENDER_SAMPLE_MAX = 8 };
static const char *const render_sample_labels[RENDER_SAMPLE_CHOICES] = {
    "Supersampling: 1x", "Supersampling: 2x", "Supersampling: 4x", "Supersampling: 8x",
};

static inline int render_sample_index(int samples) {
    for (int i = 0; i < RENDER_SAMPLE_CHOICES; ++i)
        if (samples == 1 << i) return i;
    return 0;
}

static inline void render_sample_offset(int samples, int index, float *x, float *y) {
    /* Each axis visits every stratum once. The permutation avoids lining
     * samples up along the same diagonal as isometric artwork. */
    int row = (index * 3 + 1) % samples;
    *x = (index + 0.5f) / samples - 0.5f;
    *y = (row + 0.5f) / samples - 0.5f;
}
