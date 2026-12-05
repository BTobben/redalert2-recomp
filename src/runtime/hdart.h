#pragma once
#include <stdint.h>

void hdart_open(void);
int hdart_available(void);
int hdart_overlay(const uint8_t *frame, int pitch, int width, int height, uint32_t *overlay,
                  int scale, int single_sample, int *x, int *y, int *w, int *h);

void ra2_hd_pcx_read(uint32_t file, uint32_t surface, uint32_t palette);
void ra2_hd_pcx_cached(uint32_t name, uint32_t surface);
void ra2_hd_art_copy(uint32_t dest, uint32_t source, uint32_t dest_rect, uint32_t source_rect);
void ra2_hd_shape(uint32_t dest, uint32_t address, int frame, uint32_t target_rect,
                   uint32_t source_rect, uint32_t clip_rect, uint32_t blitter);
